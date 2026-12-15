/* This file is part of the Spring engine (GPL v2 or later), see LICENSE.html */

#include "DrawThread.h"

#if defined(_WIN32) && !defined(HEADLESS) && !defined(TRACY_ENABLE)
#include <algorithm>
#include <array>
#include <cassert>
#include <string>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <vector>

#include <glad/glad.h>
#include <SDL_video.h>

#include "Rendering/GlobalRendering.h"
#include "Rendering/GL/RenderBuffers.h"
#include "Rendering/GL/glDebugGroupTimers.h"
#include "System/Config/ConfigHandler.h"
#include "System/EventHandler.h"
#include "System/LoadLock.h"
#include "System/Log/ILog.h"
#include "System/Threading/FrameSnapshot.h"

CONFIG(bool, SimDrawThread).defaultValue(false).safemodeValue(false)
	.description("Experimental. Draw the end of the previous frame on another thread during a simulation tick.");

namespace GL::DrawThread {
namespace {
using Clock = std::chrono::steady_clock;
using Stamp = Clock::time_point;

double Micros(Stamp a, Stamp b)
{
	return std::chrono::duration<double, std::micro>(b - a).count();
}

struct Picture {
	SDL_Window* window = nullptr;
	SDL_GLContext context = nullptr;
	decltype(glad_glBindFramebuffer) bind = nullptr;
	std::vector<std::function<void()>> calls;
	unsigned lists = 0;

	void Draw() const
	{
		for (const auto& call: calls)
			call();
	}
};

struct Result {
	bool attached = false;
	bool detached = false;
	Stamp begin, drawn, end;
	spring_time swapStart, swapEnd;
};

struct Stats {
	unsigned recorded = 0;
	unsigned skipped = 0;
	unsigned submitted = 0;
	unsigned lists = 0;
	unsigned calls = 0;
	unsigned barriers = 0;
	unsigned early = 0;
	unsigned drainedLists = 0;
	const char* lastBarrier = "-";
	double startup = 0;
	double draw = 0;
	double swap = 0;
	double overlap = 0;
	double swapOverlap = 0;
	double wait = 0;

	void Report(int frame)
	{
		LOG("[SimDraw] frame=%d recorded=%u submitted=%u calls=%u lists=%u barriers=%u early=%u drained=%u last=%s draw_us=%.0f swap_us=%.0f draw_overlap_us=%.0f swap_overlap_us=%.0f wait_us=%.0f startup_us=%.0f skipped=%u",
			frame, recorded, submitted, calls, lists, barriers, early, drainedLists, lastBarrier, draw, swap, overlap, swapOverlap, wait, startup, skipped);
		*this = {};
	}
};

enum class Phase { Direct, Recording, Pending, Drawing };

struct Pipeline {
	Phase phase = Phase::Direct;
	Stats stats;
	bool accelerated = false;
	unsigned cooldown = 0;
	unsigned lateStarts = 0;
	Stamp published, simBegin;
	Result result;
	spring::FrameSnapshot<Picture> worker{[this](const Picture& picture) {
		// No callbacks into the engine. All commands contain only values.
		result.attached = SDL_GL_MakeCurrent(picture.window, picture.context) == 0;
		if (!result.attached)
			return;
		result.begin = Clock::now();
		picture.Draw();
		picture.bind(GL_READ_FRAMEBUFFER_EXT, 0);
		result.drawn = Clock::now();
		result.swapStart = spring_now();
		SDL_GL_SwapWindow(picture.window);
		result.swapEnd = spring_now();
		result.end = Clock::now();
		result.detached = SDL_GL_MakeCurrent(picture.window, nullptr) == 0;
	}};
	Picture* current = nullptr; // producer only, cleared at publication
};

std::unique_ptr<Pipeline> pipeline;
bool failed = false;

template<auto& Slot, class F, class... Args>
bool CopyInputs(Picture& picture, F driver, Args... args)
{
	// Size depends on both the function and the parameter name. Never
	// assume a gl*fv pointer can be retained until after its caller returns.
	if constexpr (std::is_same_v<F, PFNGLPUSHDEBUGGROUPPROC>) {
		if (&Slot == &glad_glPushDebugGroup) {
			const auto [source, id, length, text] = std::tuple(args...);
			if (!text || length > 1024)
				return false;
			std::string copy(text, length < 0 ? std::strlen(text) : size_t(length));
			picture.calls.emplace_back([=] { driver(source, id, length, copy.c_str()); });
			return true;
		}
	}
	if constexpr (std::is_same_v<F, PFNGLLOADMATRIXFPROC>) {
		size_t n = 0;
		if (&Slot == &glad_glLoadMatrixf || &Slot == &glad_glMultMatrixf) n = 16;
		if (&Slot == &glad_glColor4fv) n = 4;
		if (&Slot == &glad_glNormal3fv || &Slot == &glad_glVertex3fv) n = 3;
		if (&Slot == &glad_glTexCoord2fv) n = 2;
		const auto [src] = std::tuple(args...);
		if (n == 0 || !src)
			return false;
		std::array<GLfloat, 16> copy{};
		std::copy_n(src, n, copy.begin());
		picture.calls.emplace_back([=] { driver(copy.data()); });
		return true;
	}
	if constexpr (std::is_same_v<F, PFNGLMATERIALFVPROC>) {
		const auto [object, key, src] = std::tuple(args...);
		if (&Slot != &glad_glMaterialfv && &Slot != &glad_glLightfv)
			return false;
		if (!src || !(key == GL_AMBIENT || key == GL_DIFFUSE || key == GL_SPECULAR ||
		    (key == GL_POSITION && &Slot == &glad_glLightfv) ||
		    (key == GL_EMISSION && &Slot == &glad_glMaterialfv)))
			return false;
		std::array<GLfloat, 4> copy{};
		std::copy_n(src, 4, copy.begin());
		picture.calls.emplace_back([=] { driver(object, key, copy.data()); });
		return true;
	}
	if constexpr (std::is_same_v<F, PFNGLPOINTPARAMETERFVPROC>) {
		const auto [key, src] = std::tuple(args...);
		if (&Slot != &glad_glPointParameterfv || key != GL_POINT_DISTANCE_ATTENUATION || !src)
			return false;
		std::array<GLfloat, 3> copy{};
		std::copy_n(src, 3, copy.begin());
		picture.calls.emplace_back([=] { driver(key, copy.data()); });
		return true;
	}
	return false;
}


void Drain()
{
	auto& picture = *pipeline->current;
	picture.Draw();
	picture.calls.clear();
	picture.lists = 0;
}

void Barrier(const char* name, unsigned key)
{
	if (pipeline->phase == Phase::Recording) {
		if (pipeline->stats.recorded == 1 && pipeline->stats.barriers < 16)
			LOG("[SimDraw] barrier=%s key=%u queued=%u lists=%u", name, key,
				unsigned(pipeline->current->calls.size()), pipeline->current->lists);
		if (pipeline->current->lists != 0) {
			pipeline->stats.drainedLists += pipeline->current->lists;
			pipeline->stats.lastBarrier = name;
		}
		++pipeline->stats.barriers;
		Drain();
	} else if (pipeline->phase != Phase::Direct) {
		++pipeline->stats.early;
		Finish();
	}
}

// Use the raw GLAD slots even for functions wrapped in myGL.h. Keep the
// driver address with each instantiation and never call back into a hook
// from the consumer. Only a small, explicit value-only subset can be queued.
template<auto& Slot, bool record, class F = std::remove_reference_t<decltype(Slot)>>
struct Hook;

template<auto& Slot, bool record, class R, class... Args>
struct Hook<Slot, record, R (APIENTRY *)(Args...)> {
	using Func = R (APIENTRY *)(Args...);
	static inline Func driver = nullptr;
	static inline const char* name = nullptr;

	static R APIENTRY Call(Args... args)
	{
		if constexpr (record) {
			static_assert(std::is_void_v<R> && (std::is_arithmetic_v<Args> && ...));
			if (pipeline->phase == Phase::Recording) {
				auto& picture = *pipeline->current;
				if constexpr (std::is_same_v<Func, PFNGLCALLLISTPROC>) {
					if (&Slot == &glad_glCallList)
						++picture.lists;
				}
				picture.calls.emplace_back([=] { driver(args...); });
				return;
			}
		}
		if constexpr (std::is_void_v<R> && !record) {
			if (pipeline->phase == Phase::Recording && CopyInputs<Slot>(*pipeline->current, driver, args...))
				return;
		}
		unsigned key = 0;
		if constexpr (std::is_same_v<Func, PFNGLGETINTEGERVPROC>) {
			if (&Slot == &glad_glGetIntegerv)
				key = std::get<0>(std::tuple(args...));
		}
		Barrier(name, key);
		return driver(args...);
	}

	static void Set(bool install, const char* symbol)
	{
		name = symbol;
		if (install) {
			driver = Slot;
			if (driver != nullptr)
				Slot = Call;
		} else {
			Slot = driver;
		}
	}
};

void RouteCalls(bool install)
{
	#define GL_CALL(name) Hook<glad_##name, false>::Set(install, #name);
	#define GL_VALUE(name) Hook<glad_##name, true>::Set(install, #name);
	#include "DrawCalls.inc"
	#undef GL_VALUE
	#undef GL_CALL
}

void SerialSwap()
{
	Drain();
	pipeline->current = nullptr;
	globalRendering->SwapBuffers(true, false);
}

} // namespace

void Begin(bool accelerated, float avgSimMs)
{
	auto& gr = *globalRendering;
	if (failed || gr.glDebug || gr.glDebugErrors || gr.forceDWMFlush != 0 ||
	    DebugGroupTimers::Enabled() || CLoadLock::GetThreadSafety() ||
	    !configHandler->GetBool("SimDrawThread"))
		return;

	if (!pipeline) {
		pipeline = std::make_unique<Pipeline>();
		LOG("[SimDraw] screen command worker enabled");
	}

	auto& p = *pipeline;
	assert(p.phase == Phase::Direct);
	if (p.accelerated != accelerated) {
		p.accelerated = accelerated;
		p.cooldown = 0;
		p.lateStarts = 0;
	}
	// Even a single probe can stall a light scene. After repeated late
	// starts, wait for at least 2 ms of sim work to hide context acquisition.
	if (p.cooldown > 0 || (p.lateStarts >= 3 && avgSimMs < 2.0f)) {
		if (p.cooldown > 0)
			--p.cooldown;
		++p.stats.skipped;
		return;
	}
	auto& picture = p.worker.Write();
	picture.window = gr.GetWindow();
	picture.context = gr.GetContext();
	picture.bind = glad_glBindFramebuffer;
	picture.calls.clear();
	picture.lists = 0;
	p.current = &picture;
	++p.stats.recorded;
	p.phase = Phase::Recording;
	RouteCalls(true);
}

bool DeferSwap(bool swap)
{
	if (!pipeline || pipeline->phase != Phase::Recording)
		return false;
	if (!swap) {
		Finish();
		return false;
	}
	pipeline->phase = Phase::Pending;
	return true;
}

void Start(int frame)
{
	if (!pipeline)
		return;

	auto& p = *pipeline;
	if (frame % 300 == 0)
		p.stats.Report(frame);

	if (p.phase != Phase::Pending)
		return;

	auto& picture = *p.current;
	if (SDL_GL_MakeCurrent(picture.window, nullptr) != 0) {
		failed = true;
		LOG_L(L_WARNING, "[SimDraw] Could not release GL context. Disabling worker.");
		Finish();
		return;
	}

	p.stats.calls += picture.calls.size();
	p.stats.lists += picture.lists;
	++p.stats.submitted;
	p.current = nullptr;
	p.phase = Phase::Drawing;
	p.published = Clock::now();
	p.worker.Submit();
	p.simBegin = Clock::now();
}

bool Recording() { return pipeline && pipeline->phase == Phase::Recording; }

void BeforeBufferUse()
{
	if (pipeline && pipeline->phase != Phase::Recording)
		Finish();
}

void Finish()
{
	if (!pipeline || pipeline->phase == Phase::Direct)
		return;

	auto& p = *pipeline;
	const auto phase = p.phase;
	p.phase = Phase::Direct;
	const auto simEnd = Clock::now();

	if (phase == Phase::Drawing)
		p.worker.Wait();
	RouteCalls(false);

	if (phase == Phase::Recording) {
		Drain();
		p.current = nullptr;
		return;
	}
	if (phase == Phase::Pending)
		return SerialSwap();

	auto& gr = *globalRendering;
	const auto& r = p.result;
	if ((r.attached && !r.detached) || SDL_GL_MakeCurrent(gr.GetWindow(), gr.GetContext()) != 0)
		throw std::runtime_error("SimDraw could not restore GL context");

	if (!r.attached) {
		failed = true;
		LOG_L(L_WARNING, "[SimDraw] Could not acquire GL context. Drawing locally.");
		p.current = &p.worker.Write();
		return SerialSwap();
	}

	// The GPU fences can be placed conservatively after presentation. Rotate
	// the owner-side buffers only now, before any client can reuse them.
	RenderBuffer::SwapRenderBuffers();
	IStreamBufferConcept::PutBufferLocks();
	gr.lastSwapBuffersEnd = r.swapEnd;
	gr.lastSwapBuffersDuration = r.swapEnd - r.swapStart;
	eventHandler.DbgTimingInfo(TIMING_SWAP, r.swapStart, r.swapEnd);

	const auto overlap = [&](Stamp a, Stamp b) {
		return std::max<double>(0, Micros(std::max(a, p.simBegin), std::min(b, simEnd)));
	};
	p.stats.startup += Micros(p.published, r.begin);
	p.stats.draw += Micros(r.begin, r.drawn);
	p.stats.swap += Micros(r.drawn, r.end);
	p.stats.overlap += overlap(r.begin, r.drawn);
	p.stats.swapOverlap += overlap(r.drawn, r.end);
	const double wait = Micros(simEnd, Clock::now());
	p.stats.wait += wait;
	if (p.accelerated) {
		// During fast forward even a short stall may cost several ticks.
		if (wait > 1000)
			p.cooldown = 30;
	} else if (r.begin >= simEnd && wait > 4000) {
		// With a light simulation, taking the context can take longer than
		// the whole tick. Leave at least 120 draws between retries.
		if (++p.lateStarts >= 3)
			p.cooldown = 120;
	} else {
		p.lateStarts = 0;
	}
}

void Shutdown()
{
	Finish();
	pipeline.reset();
}

} // namespace GL::DrawThread

#else

namespace GL::DrawThread {
	void Begin(bool, float) {}
	bool DeferSwap(bool) { return false; }
	void Start(int) {}
	void Finish() {}
	bool Recording() { return false; }
	void BeforeBufferUse() {}
	void Shutdown() {}
}

#endif

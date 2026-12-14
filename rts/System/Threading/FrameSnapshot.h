/* This file is part of the Spring engine (GPL v2 or later), see LICENSE.html */

#pragma once

#include <atomic>
#include <exception>
#include <functional>
#include <thread>
#include <utility>

namespace spring {

// One producer, one persistent consumer, at most one published snapshot.
// Build owned values (including vectors) in Write(). Relinquish all writable
// aliases on Submit(). The consumer may read until it returns. Wait() before
// reading results or destroying anything captured by the consumer.
template<class T>
class FrameSnapshot
{
public:
	explicit FrameSnapshot(std::function<void(const T&)> consume)
		: consume(std::move(consume))
		, worker([this] { Run(); })
	{}

	~FrameSnapshot()
	{
		Join();
		Signal(Stop);
		worker.join();
	}

	T& Write()
	{
		Wait();
		return data;
	}

	void Submit()
	{
		Wait();
		Signal(Ready);
	}

	bool IsIdle() const { return state.load(std::memory_order_acquire) == Idle; }

	void Wait()
	{
		Join();
		if (error)
			std::rethrow_exception(std::exchange(error, nullptr));
	}

private:
	enum : unsigned { Idle, Ready, Stop };

	void Signal(unsigned value)
	{
		state.store(value, std::memory_order_release);
		state.notify_one();
	}

	void Join() const
	{
		state.wait(Ready, std::memory_order_acquire);
	}

	void Run()
	{
		for (;;) {
			state.wait(Idle, std::memory_order_acquire);
			if (state.load(std::memory_order_relaxed) == Stop)
				return;

			try {
				consume(data);
			} catch (...) {
				error = std::current_exception();
			}
			Signal(Idle);
		}
	}

	T data{};
	std::function<void(const T&)> consume;
	std::exception_ptr error;
	std::atomic<unsigned> state{Idle};
	std::thread worker;
};

}

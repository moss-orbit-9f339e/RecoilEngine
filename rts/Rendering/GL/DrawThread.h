/* This file is part of the Spring engine (GPL v2 or later), see LICENSE.html */

#pragma once

namespace GL::DrawThread {
	// Main thread only. Record a suffix of DrawScreen. If there's a simulation
	// step next, issue it there on the GL thread. First live GL use always joins.
	void Begin(bool accelerated, float avgSimMs);
	bool DeferSwap(bool swap);
	void Start(int frame);
	bool Recording();
	void BeforeBufferUse();
	void Finish();
	void Shutdown();
}

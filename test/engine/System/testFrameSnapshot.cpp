/* This file is part of the Spring engine (GPL v2 or later), see LICENSE.html */

#include <numeric>
#include <stdexcept>
#include <thread>
#include <vector>

#include <catch_amalgamated.hpp>

#include "System/Threading/FrameSnapshot.h"

TEST_CASE("FrameSnapshot publishes a complete view and fences reuse")
{
	using View = std::vector<int>;
	int result = 0;
	unsigned count = 0;
	std::thread::id workerId;
	{
		spring::FrameSnapshot<View> worker([&](const View& data) {
			workerId = std::this_thread::get_id();
			++count;
			if (data.empty())
				throw std::invalid_argument("no data");

			result = std::accumulate(data.begin(), data.end(), 0);
		});

		worker.Submit();
		REQUIRE_THROWS_AS(worker.Wait(), std::invalid_argument);
		REQUIRE(workerId != std::this_thread::get_id());

		for (int i = 1; i <= 1000; ++i) {
			const int size = 1 + i % 73;
			worker.Write().assign(size, i);
			worker.Submit();
			worker.Wait();
			REQUIRE(result == size * i);
		}

		worker.Write().assign(3, 7);
		worker.Submit();
		worker.Write().assign(2, 13);
		REQUIRE(result == 21);
		worker.Submit();
	}
	CHECK(result == 26);
	CHECK(count == 1003);
}

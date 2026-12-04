// Standalone regression test (no service dependencies):
// g++ -std=c++17 -Wall -Wextra -pedantic tests/timepoint_sampling_test.cpp -o /tmp/timepoint_sampling_test && /tmp/timepoint_sampling_test
#include "../src/TimepointSampling.h"
#include <cassert>
#include <limits>

using OpenWifi::TimepointSampling::Action;
using OpenWifi::TimepointSampling::Next;
using OpenWifi::TimepointSampling::CounterDelta;

int main() {
	assert(Next(0, 0, 60, true, 0, 0) == Action::Ignore);
	assert(Next(0, 1000, 60, true, 0, 100) == Action::Baseline);
	assert(Next(1000, 1060, 60, false, 100, 160) == Action::Baseline);
	assert(Next(1000, 1000, 60, true, 100, 100) == Action::Ignore);
	assert(Next(1000, 999, 60, true, 100, 99) == Action::Ignore);
	assert(Next(1000, 1059, 60, true, 100, 159) == Action::Ignore);
	assert(Next(1000, 1060, 60, true, 100, 160) == Action::Persist);
	assert(Next(1000, 1060, 600, true, 100, 160) == Action::Ignore);
	assert(Next(1000, 1600, 600, true, 100, 700) == Action::Persist);
	assert(Next(1000, 1060, 0, true, 100, 160) == Action::Persist);
	assert(Next(1000, 1060, 600, true, 100, 10) == Action::Baseline);
	assert(Next(1000, 1001, std::numeric_limits<uint64_t>::max(), true, 100, 101) == Action::Ignore);
	// A skipped report must not advance the sampled baseline. A new interval
	// applies on the next state; changing it must not recreate AP objects.
	uint64_t base = 1000;
	unsigned points = 0;
	for (uint64_t t = 1060; t <= 2200; t += 60) {
		if (Next(base, t, 600, true, 100, 100 + t - 1000) == Action::Persist) {
			++points;
			base = t;
		}
	}
	assert(points == 2 && base == 2200);
	assert(Next(base, 2260, 60, true, 1300, 1360) == Action::Persist);
	assert(CounterDelta(1000, 400) == 600);
	assert(CounterDelta(40, 400) == 40);
	assert(CounterDelta(400, 400) == 0);
	assert(CounterDelta(0, 400) == 0);
}

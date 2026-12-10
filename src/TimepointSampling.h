#pragma once

#include <cstdint>

namespace OpenWifi::TimepointSampling {
	// Event time, not worker wall time: queued telemetry retains its cadence.
	// The first valid state and states before connection/health readiness only
	// establish a baseline. Zero is retained as the legacy (unthrottled) interval.
	enum class Action { Ignore, Baseline, Persist };

	constexpr Action Next(uint64_t previous, uint64_t current, uint64_t interval,
						  bool ready, uint64_t previousUptime, uint64_t currentUptime) noexcept {
		if (current == 0 || (previous != 0 && current <= previous))
			return Action::Ignore;
		if (previous == 0 || !ready ||
			(previousUptime != 0 && currentUptime != 0 && currentUptime < previousUptime))
			return Action::Baseline;
		return current - previous >= interval ? Action::Persist : Action::Ignore;
	}

	// On a counter reset, only the newly observed value is known. Do not wrap
	// an unsigned subtraction into a huge bandwidth/delta.
	constexpr uint64_t CounterDelta(uint64_t current, uint64_t previous) noexcept {
		return current >= previous ? current - previous : current;
	}
} // namespace OpenWifi::TimepointSampling

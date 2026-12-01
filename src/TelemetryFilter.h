#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>
#include <system_error>

namespace OpenWifi::TelemetryFilter {
	// OWGW publishes state, healthcheck and connection with its device serial as the key.
	// Require a complete hexadecimal serial (not a prefix parsed by stoull).
	inline std::optional<uint64_t> ParseSerial(std::string_view Key) noexcept {
		if (Key.empty() || Key.size() > 16)
			return std::nullopt;
		uint64_t Serial = 0;
		const auto *End = Key.data() + Key.size();
		const auto Result = std::from_chars(Key.data(), End, Serial, 16);
		if (Result.ec != std::errc{} || Result.ptr != End)
			return std::nullopt;
		return Serial;
	}

	// Caller holds the receiver's registry lock throughout lookup and use.
	template <typename Registry>
	bool HasStateWatcher(const Registry &Notifiers, uint64_t Serial) {
		const auto It = Notifiers.find(Serial);
		return It != Notifiers.end() && !It->second.empty();
	}

	// Preserve health/connection's existing first matching watcher semantics.
	template <typename Registry>
	auto FindDeviceWatcher(const Registry &Notifiers, uint64_t Serial) {
		return std::find_if(Notifiers.begin(), Notifiers.end(), [Serial](const auto &Entry) {
			return Entry.second.find(Serial) != Entry.second.end();
		});
	}
} // namespace OpenWifi::TelemetryFilter

#pragma once

#include <charconv>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace OpenWifi::TimepointRequestLimit {
	inline constexpr std::uint64_t Default = 1000;
	inline constexpr std::uint64_t Largest =
		static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());

	inline std::optional<std::uint64_t> ParsePositive(std::string_view Value) {
		if (Value.empty()) return std::nullopt;
		std::uint64_t Number = 0;
		const auto *End = Value.data() + Value.size();
		const auto Result = std::from_chars(Value.data(), End, Number);
		if (Result.ec != std::errc{} || Result.ptr != End || Number == 0 || Number > Largest)
			return std::nullopt;
		return Number;
	}

	inline std::optional<std::uint64_t> ParseMaximum(std::string_view Value) {
		const auto Maximum = ParsePositive(Value);
		if (!Maximum || *Maximum < Default) return std::nullopt;
		return Maximum;
	}

	// Consume the actual query parameter list. Reject duplicate aliases, rather
	// than selecting a value that could mask an invalid or excessive request.
	template <typename Parameters>
	std::optional<std::uint64_t> Resolve(const Parameters &Query, std::uint64_t Maximum) {
		if (Maximum < Default || Maximum > Largest) return std::nullopt;
		std::optional<std::uint64_t> Requested;
		for (const auto &[Name, Value] : Query) {
			if (Name != "maxRecords" && Name != "limit") continue;
			if (Requested) return std::nullopt;
			Requested = ParsePositive(Value);
			if (!Requested || *Requested > Maximum) return std::nullopt;
		}
		return Requested.value_or(Default);
	}
} // namespace OpenWifi::TimepointRequestLimit

#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

namespace OpenWifi::TimepointGrouping {
	template <typename Point>
	using Groups = std::vector<std::vector<const Point *>>;

	// Borrow records from the caller; the input must remain alive and unchanged
	// until consumers finish using the groups. Allocate only occupied buckets.
	template <typename Point>
	Groups<Point> Build(const std::vector<Point> &points) {
		Groups<Point> result;
		if (points.empty())
			return result;

		std::vector<const Point *> ordered;
		ordered.reserve(points.size());
		std::uint64_t first = points.front().timestamp;
		for (const auto &point : points) {
			first = std::min(first, point.timestamp);
			ordered.push_back(&point);
		}
		std::sort(ordered.begin(), ordered.end(), [](auto a, auto b) {
			return std::tie(a->serialNumber, a->timestamp, a->id) <
				   std::tie(b->serialNumber, b->timestamp, b->id);
		});

		// Keep the old minimum-positive-per-device-interval policy. Ignore
		// equal timestamps rather than letting them erase a valid interval.
		std::uint64_t interval = 0;
		for (std::size_t i = 1; i < ordered.size(); ++i) {
			const auto *a = ordered[i - 1];
			const auto *b = ordered[i];
			if (a->serialNumber != b->serialNumber)
				continue;
			const auto gap = b->timestamp - a->timestamp;
			if (gap && (!interval || gap < interval))
				interval = gap;
		}
		// No interval can be inferred from one sample per device; keep all
		// observations in one group, as before. Otherwise index sparse slots
		// directly: subtraction is safe because first is the global minimum.
		std::map<std::uint64_t, std::vector<const Point *>> buckets;
		for (const auto *point : ordered)
			buckets[interval ? (point->timestamp - first) / interval : 0].push_back(point);
		result.reserve(buckets.size());
		for (auto &[slot, group] : buckets) {
			(void)slot;
			std::sort(group.begin(), group.end(), [](auto a, auto b) {
				return std::tie(a->timestamp, a->serialNumber, a->id) <
					   std::tie(b->timestamp, b->serialNumber, b->id);
			});
			result.emplace_back(std::move(group));
		}
		return result;
	}
} // namespace OpenWifi::TimepointGrouping

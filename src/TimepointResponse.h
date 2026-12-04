#pragma once

#include <ostream>

namespace OpenWifi::TimepointResponse {
	inline void CheckOutput(const std::ostream &out) {
		if (!out.good())
			throw std::ios_base::failure("timepoint response stream failed");
	}

	// Write exactly the existing nested points/stats shape. The serializer owns
	// only one temporary JSON object at a time. ReleasePoints may invalidate
	// groups after the points section; no group is accessed after that callback.
	template <class Groups, class Stats, class Serialize, class Release>
	void Write(std::ostream &out, const Groups &groups, const Stats &stats,
			   bool includePoints, bool includeStats, Serialize &&serialize,
			   Release &&releasePoints) {
		out << '{';
		if (includePoints) {
			out << "\"points\":[";
			bool firstGroup = true;
			for (const auto &group : groups) {
				if (!firstGroup)
					out << ',';
				firstGroup = false;
				out << '[';
				bool firstPoint = true;
				for (const auto *point : group) {
					if (!firstPoint)
						out << ',';
					firstPoint = false;
					CheckOutput(out);
					serialize(out, *point);
					CheckOutput(out);
				}
				out << ']';
			}
			out << ']';
		}
		releasePoints();
		if (includeStats) {
			if (includePoints)
				out << ',';
			out << "\"stats\":[";
			bool firstStat = true;
			for (const auto &stat : stats) {
				if (!firstStat)
					out << ',';
				firstStat = false;
				CheckOutput(out);
				serialize(out, stat);
				CheckOutput(out);
			}
			out << ']';
		}
		out << '}';
		CheckOutput(out);
	}
} // namespace OpenWifi::TimepointResponse

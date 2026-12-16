#pragma once

namespace OpenWifi {
	// Only the venue worker mutates this fence. It intentionally uses the
	// processed connection stream, not comparisons between unrelated clocks.
	// Initial state-based discovery is still allowed for newly created watchers.
	class APLiveState {
	  public:
		bool AcceptsLiveTelemetry() const noexcept { return !Disconnected_; }
		void MarkConnected() noexcept { Disconnected_ = false; }

		template <typename Info, typename Point>
		void MarkDisconnected(Info &info, Point &base) {
			Disconnected_ = true;
			info.connected = false;
			info.associations_2g = info.associations_5g = info.associations_6g = 0;
			info.health = info.uptime = 0;
			info.memory = 0.0;
			// Assignment from an empty object releases nested vector/string storage.
			// Do not touch identity, last-observed timestamps, counters, or DB history.
			base = Point{};
		}

	  private:
		bool Disconnected_ = false;
	};
} // namespace OpenWifi

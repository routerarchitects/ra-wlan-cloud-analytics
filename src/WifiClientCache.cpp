//
// Created by stephane bourque on 2021-08-11.
//

#include <mutex>

#include "StorageService.h"
#include "WifiClientCache.h"
#include "fmt/format.h"
#include "framework/utils.h"

namespace OpenWifi {

	int WifiClientCache::Start() {
		poco_notice(Logger(), "Starting...");
		TimerCallback_ = std::make_unique<Poco::TimerCallback<WifiClientCache>>(
			*this, &WifiClientCache::onTimer);
		Timer_.setStartInterval(30 * 1000);			// first run in 20 seconds
		Timer_.setPeriodicInterval(60 * 60 * 1000); // 1 hours
		Timer_.start(*TimerCallback_);
		return 0;
	}

	void WifiClientCache::Stop() {
		poco_notice(Logger(), "Stopping...");
		Timer_.stop();
		poco_notice(Logger(), "Stopped...");
	}

	void WifiClientCache::onTimer([[maybe_unused]] Poco::Timer &timer) {
		{
			std::lock_guard G(Mutex_);
			if (!Refresh_.Begin()) return;
		}
		try {
			std::vector<std::pair<std::string, std::string>> WifiClients;
			const bool loaded = StorageService()->WifiClientHistoryDB().GetClientMacs(WifiClients);
			if (!loaded) {
				std::lock_guard G(Mutex_);
				Refresh_.End();
				return;
			}
			std::size_t invalid = 0;
			auto next = WifiCacheIndex::Build(WifiClients, invalid);
			bool published;
			{
				std::lock_guard G(Mutex_);
				published = Refresh_.Apply(next);
				if (published) Cache_.swap(next);
				Refresh_.End();
			}
			// The old snapshot (and DB rows) are freed outside the mutex.
			if (!published) {
				poco_warning(Logger(), "Client cache refresh exceeded mutation budget; keeping live index.");
			}
			if (invalid)
				poco_warning(Logger(), fmt::format("Client cache ignored {} malformed MAC rows.", invalid));
		} catch (...) {
			{
				std::lock_guard G(Mutex_);
				Refresh_.End();
			}
			poco_warning(Logger(), "Client cache refresh failed; keeping live index.");
		}
	}

	void WifiClientCache::AddSerialNumber(const std::string &venue_id, const std::string &S) {
		uint64_t number = 0;
		if (!WifiCacheIndex::Parse(S, number)) return;
		std::lock_guard G(Mutex_);
		WifiCacheIndex::Add(Cache_[venue_id], number);
		// Also record an already-present MAC: it may be absent from the DB snapshot.
		Refresh_.Record(venue_id, number, true);
	}

	void WifiClientCache::DeleteSerialNumber(const std::string &venue_id, const std::string &S) {
		uint64_t number = 0;
		if (!WifiCacheIndex::Parse(S, number)) return;
		std::lock_guard G(Mutex_);
		auto venue = Cache_.find(venue_id);
		if (venue != Cache_.end()) WifiCacheIndex::Remove(venue->second, number);
		Refresh_.Record(venue_id, number, false);
	}

	uint64_t Reverse(uint64_t N) {
		uint64_t Res = 0;

		for (int i = 0; i < 16; i++) {
			Res = (Res << 4) + (N & 0x000000000000000f);
			N >>= 4;
		}
		Res >>= 16;
		return Res;
	}

	void WifiClientCache::ReturnNumbers(const std::string &S, uint HowMany,
										const std::vector<uint64_t> &SNArr,
										std::vector<uint64_t> &A, bool ReverseResult) {
		std::lock_guard G(Mutex_);

		if (S.length() == 12) {
			uint64_t SN = std::stoull(S, nullptr, 16);
			auto It = std::lower_bound(SNArr.begin(), SNArr.end(), SN);
			if (It != SNArr.end() && *It == SN) {
				A.push_back(ReverseResult ? Reverse(*It) : *It);
			}
		} else if (S.length() < 12) {
			std::string SS{S};
			SS.insert(SS.end(), 12 - SS.size(), '0');
			uint64_t SN = std::stoull(SS, nullptr, 16);
			auto LB = std::lower_bound(SNArr.begin(), SNArr.end(), SN);
			if (LB != SNArr.end()) {
				for (; LB != SNArr.end() && HowMany; ++LB, --HowMany) {
					if (ReverseResult) {
						const auto TSN =
							ReverseSerialNumber(Utils::IntToSerialNumber(Reverse(*LB)));
						if (S == TSN.substr(0, S.size())) {
							A.emplace_back(Reverse(*LB));
						} else {
							break;
						}
					} else {
						const auto TSN = Utils::IntToSerialNumber(*LB);
						if (S == TSN.substr(0, S.size())) {
							A.emplace_back(*LB);
						} else {
							break;
						}
					}
				}
			}
		}
	}

	void WifiClientCache::FindNumbers(const std::string &venueId, const std::string &SerialNumber,
									  std::uint64_t StartingOffset, std::uint64_t HowMany,
									  std::vector<uint64_t> &A) {
		std::lock_guard G(Mutex_);

		A.clear();
		auto VenueIt = Cache_.find(venueId);
		if (VenueIt == Cache_.end())
			return;

		if (SerialNumber.empty()) {
			auto Start = VenueIt->second.SNs_.begin();
			std::uint64_t Offset = 0;
			while (HowMany && Start != VenueIt->second.SNs_.end()) {
				if (Offset >= StartingOffset) {
					A.push_back(*Start);
					HowMany--;
				}
				Start++;
				Offset++;
			}
			return;
		}

		if (SerialNumber[0] == '*') {
			std::string Reversed;
			std::copy(rbegin(SerialNumber), rend(SerialNumber) - 1, std::back_inserter(Reversed));
			if (Reversed.empty())
				return;
			return ReturnNumbers(Reversed, HowMany, VenueIt->second.Reverse_SNs_, A, true);
		} else {
			return ReturnNumbers(SerialNumber, HowMany, VenueIt->second.SNs_, A, false);
		}
	}
} // namespace OpenWifi
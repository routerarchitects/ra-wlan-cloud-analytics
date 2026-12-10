#pragma once

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace OpenWifi::BoardVenuePolicy {
	// API mutations and automatic retirement share this process-local lock.
	// Never acquire the coordinator mutex while holding this lock in an API handler.
	inline std::mutex MutationMutex;

	inline bool NormalizeUUID(std::string &Id) {
		if (Id.size() != 36)
			return false;
		for (std::size_t I = 0; I < Id.size(); ++I) {
			const char C = Id[I];
			if (I == 8 || I == 13 || I == 18 || I == 23) {
				if (C != '-') return false;
			} else if (C >= 'A' && C <= 'F') {
				Id[I] = static_cast<char>(C - 'A' + 'a');
			} else if (!((C >= '0' && C <= '9') || (C >= 'a' && C <= 'f'))) {
				return false;
			}
		}
		return true;
	}

	inline bool SameUUID(std::string Left, std::string Right) {
		return NormalizeUUID(Left) && NormalizeUUID(Right) && Left == Right;
	}

	// Only the first legacy venue is monitored by VenueCoordinator. The list API
	// can still find all legacy entries for compatibility. New writes require one.
	template <typename Board>
	bool MatchesVenue(const Board &B, const std::string &VenueId, bool PrimaryOnly) {
		if (B.venueList.empty()) return false;
		if (PrimaryOnly) return SameUUID(B.venueList.front().id, VenueId);
		return std::any_of(B.venueList.begin(), B.venueList.end(), [&](const auto &V) {
			return SameUUID(V.id, VenueId);
		});
	}

	// Explicit updates must keep the existing primary venue. Omitted venueList
	// preserves legacy configuration; explicit updates may normalize a legacy list.
	template <typename Board>
	bool CanUpdateVenue(const Board &Existing, const Board &Requested) {
		return Requested.venueList.size() == 1 &&
			MatchesVenue(Existing, Requested.venueList.front().id, true);
	}

	template <typename Board>
	bool ApplyVenueUpdate(Board &Existing, const Board &Requested, bool HasVenue) {
		if (!HasVenue) return true;
		if (!CanUpdateVenue(Existing, Requested)) return false;
		auto Venue = Requested.venueList.front();
		// Keep the stored identity spelling stable for existing watchers/history.
		Venue.id = Existing.venueList.front().id;
		Existing.venueList = {Venue};
		return true;
	}

	// A retry reuses the board without modifying metadata or deleting history.
	// A different configuration requires an explicit update, not another board.
	template <typename Board>
	bool SameConfiguration(const Board &A, const Board &B) {
		if (A.venueList.size() != 1 || B.venueList.size() != 1) return false;
		const auto &X = A.venueList.front();
		const auto &Y = B.venueList.front();
		return SameUUID(X.id, Y.id) && X.interval == Y.interval &&
			X.retention == Y.retention && X.monitorSubVenues == Y.monitorSubVenues &&
			X.name == Y.name && X.description == Y.description &&
			A.info.name == B.info.name && A.info.description == B.info.description;
	}

	// Reuse the error-aware keyset reader added by review-fixes-v2. An incomplete
	// scan is not equivalent to zero matches. Callers must fail closed on errors.
	template <typename DB, typename Board>
	bool FindBoards(DB &Database, const std::string &VenueId, bool PrimaryOnly,
					std::vector<Board> &Matches) {
		Matches.clear();
		std::string After;
		constexpr std::size_t PageSize = 100;
		for (;;) {
			std::vector<Board> Page;
			if (!Database.GetRetentionPage(After, PageSize, Page)) {
				Matches.clear();
				return false;
			}
			if (Page.empty()) return true;
			for (const auto &B : Page)
				if (MatchesVenue(B, VenueId, PrimaryOnly)) Matches.push_back(B);
			const auto Next = Page.back().info.id;
			if (Next.empty() || Next == After) {
				Matches.clear();
				return false;
			}
			After = Next;
			if (Page.size() < PageSize) return true;
		}
	}
} // namespace OpenWifi::BoardVenuePolicy

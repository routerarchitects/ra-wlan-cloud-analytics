//
// Created by stephane bourque on 2022-03-10.
//

#include "VenueCoordinator.h"
#include "RESTAPI/BoardVenuePolicy.h"
#include "StorageService.h"
#include "TelemetryFilter.h"
#include "VenueWatcher.h"
#include "fmt/core.h"
#include "framework/MicroServiceFuncs.h"
#include "sdks/SDK_prov.h"

namespace OpenWifi {

	int VenueCoordinator::Start() {
		poco_notice(Logger(), "Starting...");
		GetBoardList();
		Running_ = true;
		Worker_.start(*this);

		ReconcileTimerCallback_ = std::make_unique<Poco::TimerCallback<VenueCoordinator>>(
			*this, &VenueCoordinator::onReconcileTimer);
		ReconcileTimerTimer_.setStartInterval(3 * 60 * 1000);
		ReconcileTimerTimer_.setPeriodicInterval(3 * 60 * 1000); // 1 hours
		ReconcileTimerTimer_.start(*ReconcileTimerCallback_, MicroServiceTimerPool());

		return 0;
	}

	void VenueCoordinator::onReconcileTimer([[maybe_unused]] Poco::Timer &timer) {
		std::lock_guard G(Mutex_);
		Utils::SetThreadName("brd-refresh");

		poco_information(Logger(), "Starting to reconcile board information.");
		// UpdateBoard can retire (erase) a watcher. Iterate a stable list of IDs.
		std::vector<std::string> BoardIds;
		BoardIds.reserve(Watchers_.size());
		for (const auto &Entry : Watchers_)
			BoardIds.push_back(Entry.first);
		for (const auto &board_id : BoardIds) {
			poco_information(Logger(), fmt::format("Updating: {}", board_id));
			UpdateBoard(board_id);
		}
		poco_information(Logger(), "Finished reconciling board information.");
	}

	void VenueCoordinator::GetBoardList() {
		BoardsToWatch_.clear();
		auto F = [&](const AnalyticsObjects::BoardInfo &B) -> bool {
			BoardsToWatch_.insert(B);
			// poco_information(Logger(),fmt::format("Starting watch for {}.", B.info.name));
			return true;
		};
		StorageService()->BoardsDB().Iterate(F);
	}

	void VenueCoordinator::Stop() {
		poco_notice(Logger(), "Stopping...");
		Running_ = false;
		ReconcileTimerTimer_.stop();
		Worker_.wakeUp();
		Worker_.join();
		{
			std::lock_guard G(Mutex_);
			while (!Watchers_.empty()) {
				const auto BoardId = Watchers_.begin()->first;
				StopBoard(BoardId);
			}
			ExistingBoards_.clear();
			BoardsToWatch_.clear();
		}
		poco_notice(Logger(), "Stopped...");
	}

	void VenueCoordinator::run() {
		Utils::SetThreadName("venue-coord");
		while (Running_) {
			Poco::Thread::trySleep(60000);
			if (!Running_)
				break;

			std::lock_guard G(Mutex_);
			GetBoardList();

			if (!BoardsToWatch_.empty()) {
				for (const auto &board_to_start : BoardsToWatch_) {
					if (board_to_start.venueList.empty()) {
						StopBoard(board_to_start.info.id);
						continue;
					}
					bool VenueExists = true;
					if (!Watching(board_to_start.info.id)) {
						StartBoard(board_to_start);
					} else if (SDK::Prov::Venue::Exists(nullptr, board_to_start.venueList[0].id,
														VenueExists) &&
							   !VenueExists) {
						RetireBoard(board_to_start);
					}
				}
			}
		}
	}

	void VenueCoordinator::RetireBoard(const AnalyticsObjects::BoardInfo &B) {
		// Lock order: coordinator, then board mutation. API handlers release
		// MutationMutex before invoking coordinator methods.
		std::lock_guard CoordinatorGuard(Mutex_);
		std::lock_guard MutationGuard(BoardVenuePolicy::MutationMutex);
		AnalyticsObjects::BoardInfo Current;
		if (B.venueList.empty() ||
			!StorageService()->BoardsDB().GetRecord("id", B.info.id, Current) ||
			!BoardVenuePolicy::MatchesVenue(Current, B.venueList.front().id, true))
			return;
		Logger().error(fmt::format(
			"Venue board '{}' is no longer in the system. Retiring its associated board.",
			Current.venueList.front().name));
		if (!StorageService()->BoardsDB().DeleteRecord("id", Current.info.id)) {
			poco_error(Logger(), "Could not retire board; keeping its watcher and history.");
			return;
		}
		StopBoard(Current.info.id);
		if (!StorageService()->TimePointsDB().DeleteBoard(Current.info.id))
			poco_error(Logger(), "Could not delete timepoints for retired board.");
	}

	bool VenueCoordinator::GetDevicesForBoard(const AnalyticsObjects::BoardInfo &B,
											  std::vector<uint64_t> &Devices, bool &VenueExists) {
		ProvObjects::VenueDeviceList VDL;

		if (SDK::Prov::Venue::GetDevices(nullptr, B.venueList[0].id,
										 B.venueList[0].monitorSubVenues, VDL, VenueExists)) {
			// Reject an invalid discovery snapshot as a whole. Do not remove valid
			// registrations merely because provisioning returned malformed data.
			std::vector<uint64_t> Validated;
			Validated.reserve(VDL.devices.size());
			for (const auto &device : VDL.devices) {
				const auto Serial = TelemetryFilter::ParseSerial(device);
				if (!Serial) {
					poco_warning(Logger(), "Invalid device serial in venue discovery; keeping existing membership.");
					return false;
				}
				Validated.push_back(*Serial);
			}
			std::sort(Validated.begin(), Validated.end());
			Validated.erase(std::unique(Validated.begin(), Validated.end()), Validated.end());
			Devices.swap(Validated);
			return true;
		}

		// StartBoard/UpdateBoard own retirement. Do not retire twice.
		return false;
	}

	bool VenueCoordinator::StartBoard(const AnalyticsObjects::BoardInfo &B) {
		if (B.venueList.empty())
			return true;

		bool VenueExists = true;
		std::vector<uint64_t> Devices;
		if (GetDevicesForBoard(B, Devices, VenueExists)) {
			std::lock_guard G(Mutex_);
			return StartBoardWithDevices(B, Devices);
		}

		if (!VenueExists) {
			RetireBoard(B);
			return false;
		}

		poco_information(Logger(), fmt::format("Could not start board {}", B.info.name));
		return false;
	}

	bool VenueCoordinator::StartBoardWithDevices(const AnalyticsObjects::BoardInfo &B,
												 const std::vector<uint64_t> &Devices) {
		ExistingBoards_[B.info.id] = Devices;
		Watchers_[B.info.id] =
			std::make_shared<VenueWatcher>(B.info.id, B.venueList[0].id, Logger(), Devices,
										   B.venueList[0].interval);
		Watchers_[B.info.id]->Start();
		poco_information(Logger(), fmt::format("Started board {} for venue {}", B.info.name,
											   B.venueList[0].id));
		return true;
	}

	void VenueCoordinator::StopBoard(const std::string &id) {
		std::lock_guard G(Mutex_);

		auto it = Watchers_.find(id);
		if (it != Watchers_.end()) {
			it->second->Stop();
			Watchers_.erase(it);
		}
		ExistingBoards_.erase(id);
	}

	void VenueCoordinator::UpdateBoard(const std::string &id) {
		// Serialize the DB read and watcher membership changes with StopBoard/run.
		std::lock_guard G(Mutex_);
		AnalyticsObjects::BoardInfo B;
		if (StorageService()->BoardsDB().GetRecord("id", id, B)) {
			if (B.venueList.empty()) {
				StopBoard(id);
				return;
			}
			// Venue identity is immutable; do not rebuild a watcher for a different venue.
			// Apply interval changes even if device discovery is temporarily unavailable.
			const auto CurrentWatcher = Watchers_.find(id);
			if (CurrentWatcher != Watchers_.end()) {
				if (!BoardVenuePolicy::SameUUID(CurrentWatcher->second->Venue(), B.venueList.front().id)) {
					poco_error(Logger(), "Unexpected venue change for board; ignoring update.");
					return;
				}
				CurrentWatcher->second->SetInterval(B.venueList.front().interval);
			}
			std::vector<uint64_t> Devices;
			bool VenueExists = true;
			if (GetDevicesForBoard(B, Devices, VenueExists)) {
				auto it = ExistingBoards_.find(id);
				if (it != ExistingBoards_.end()) {
					if (it->second != Devices) {
						auto it2 = Watchers_.find(id);
						if (it2 != Watchers_.end()) {
							it2->second->ModifySerialNumbers(Devices);
						}
						ExistingBoards_[id] = Devices;
						poco_information(Logger(), fmt::format("Modified board {}", B.info.name));
					} else {
						poco_information(Logger(),
										 fmt::format("No device changes in board {}", B.info.name));
					}
				}
				return;
			}

			if (!VenueExists) {
				RetireBoard(B);
				return;
			}

			poco_information(Logger(), fmt::format("Could not modify board {}", B.info.name));
		}
	}

	bool VenueCoordinator::Watching(const std::string &id) {
		std::lock_guard G(Mutex_);
		return (ExistingBoards_.find(id) != ExistingBoards_.end());
	}

	void VenueCoordinator::AddBoard(const std::string &id) {
		std::lock_guard G(Mutex_);

		AnalyticsObjects::BoardInfo B;
		if (StorageService()->BoardsDB().GetRecord("id", id, B))
			BoardsToWatch_.insert(B);
		else
			poco_information(Logger(), fmt::format("Board {} does not seem to exist", id));
	}

	void VenueCoordinator::GetDevices(std::string &id, AnalyticsObjects::DeviceInfoList &DIL,
									  uint64_t offset, uint64_t limit) {
		std::lock_guard G(Mutex_);

		auto it = Watchers_.find(id);
		if (it != end(Watchers_)) {
			it->second->GetDevices(DIL.devices, offset, limit);
		}
	}
} // namespace OpenWifi

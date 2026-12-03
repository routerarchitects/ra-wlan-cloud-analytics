//
//	License type: BSD 3-Clause License
//	License copy: https://github.com/Telecominfraproject/wlan-cloud-ucentralgw/blob/master/LICENSE
//
//	Created by Stephane Bourque on 2021-03-04.
//	Arilia Wireless Inc.
//

#include "StorageService.h"
#include "RESTObjects/RESTAPI_ProvObjects.h"
#include "fmt/format.h"
#include "framework/MicroServiceFuncs.h"
#include "framework/utils.h"

namespace OpenWifi {

	int Storage::Start() {
		poco_notice(Logger(), "Starting...");
		std::lock_guard Guard(Mutex_);

		StorageClass::Start();

		BoardsDB_ = std::make_unique<OpenWifi::BoardsDB>(dbType_, *Pool_, Logger());
		TimePointsDB_ = std::make_unique<OpenWifi::TimePointDB>(dbType_, *Pool_, Logger());
		WifiClientHistoryDB_ =
			std::make_unique<OpenWifi::WifiClientHistoryDB>(dbType_, *Pool_, Logger());

		TimePointsDB_->Create();
		BoardsDB_->Create();
		WifiClientHistoryDB_->Create();

		PeriodicCleanup_ = MicroServiceConfigGetInt("storage.cleanup.interval", 6 * 60 * 60);
		if (PeriodicCleanup_ < 1 * 60 * 60)
			PeriodicCleanup_ = 1 * 60 * 60;

		Updater_.start(*this);

		TimerCallback_ = std::make_unique<Poco::TimerCallback<Storage>>(*this, &Storage::onTimer);
		Timer_.setStartInterval(60 * 1000);						   // first run in 20 seconds
		Timer_.setPeriodicInterval((long)PeriodicCleanup_ * 1000); // 1 hours
		Timer_.start(*TimerCallback_);

		return 0;
	}

	void Storage::onTimer([[maybe_unused]] Poco::Timer &timer) {
		BoardsDB::RecordVec BoardList;
		std::string AfterId;
		const uint64_t batch = 100;
		const auto now = Utils::Now();
		poco_information(Logger(), "Starting cleanup of TimePoint Database");
		while (Running_) {
			if (!BoardsDB().GetRetentionPage(AfterId, batch, BoardList)) {
				poco_error(Logger(), "Board retention query failed; retry at the next cleanup.");
				return;
			}
			if (BoardList.empty())
				break;
			for (const auto &board : BoardList) {
				if (!Running_)
					return;
				// A board currently monitors only its first venue. Zero/unset retention
				// or a cutoff before the epoch must not delete history.
				if (board.venueList.empty())
					continue;
				const auto retention = board.venueList.front().retention;
				if (retention == 0 || retention >= now)
					continue;
				if (!TimePointsDB().DeleteRecords(fmt::format(" boardId='{}' and timestamp<{}",
												 ORM::Escape(board.info.id), now - retention))) {
					poco_error(Logger(), "Timepoint retention deletion failed; retry at the next cleanup.");
					return;
				}
			}
			if (BoardList.size() < batch)
				break;
			const auto &LastId = BoardList.back().info.id;
			if (LastId.empty() || LastId == AfterId) {
				poco_error(Logger(), "Board retention pagination did not advance.");
				return;
			}
			AfterId = LastId;
		}

		if (!Running_)
			return;
		const auto MaxDays = MicroServiceConfigGetInt("wificlient.age.limit", 14);
		constexpr uint64_t SecondsPerDay = 24 * 60 * 60;
		if (MaxDays > 0 && static_cast<uint64_t>(MaxDays) <= now / SecondsPerDay) {
			const auto LowerDate = now - static_cast<uint64_t>(MaxDays) * SecondsPerDay;
			poco_information(Logger(),
				fmt::format("Removing WiFi Clients history older than {} days.", MaxDays));
			if (!WifiClientHistoryDB().DeleteRecords(fmt::format(" timestamp<{} ", LowerDate))) {
				poco_error(Logger(), "WiFi client retention deletion failed; retry at the next cleanup.");
				return;
			}
		}
		poco_information(Logger(), fmt::format("Done cleanup of databases. Next run in {} seconds.",
											   PeriodicCleanup_));
	}

	void Storage::run() {
		Utils::SetThreadName("strg-updtr");
		Running_ = true;
		bool FirstRun = true;
		long Retry = 2000;
		while (Running_) {
			if (!FirstRun)
				Poco::Thread::trySleep(Retry);
			if (!Running_)
				break;
			FirstRun = false;
			Retry = 2000;
		}
	}

	void Storage::Stop() {
		poco_notice(Logger(), "Stopping...");
		Running_ = false;
		Timer_.stop();
		Updater_.wakeUp();
		Updater_.join();
		poco_notice(Logger(), "Stopped...");
	}
} // namespace OpenWifi

// namespace
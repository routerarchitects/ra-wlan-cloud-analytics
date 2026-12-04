//
// Created by stephane bourque on 2022-03-10.
//

#include "VenueWatcher.h"

#include <algorithm>
#include <iterator>
#include "DeviceStatusReceiver.h"
#include "HealthReceiver.h"
#include "StateReceiver.h"

namespace OpenWifi {

	void VenueWatcher::Start() {
		std::lock_guard Lifecycle(LifecycleMutex_);
		if (Running_)
			return;
		poco_notice(Logger(), "Starting...");
		{
			std::lock_guard G(Mutex_);
			for (const auto &mac : SerialNumbers_) {
				auto ap = std::make_shared<AP>(mac, venue_id_, boardId_, Logger());
				APs_[mac] = ap;
			}
			Running_ = true;
		}

		for (const auto &i : SerialNumbers_)
			StateReceiver()->Register(i, this);

		DeviceStatusReceiver()->Register(SerialNumbers_, this);
		HealthReceiver()->Register(SerialNumbers_, this);
		Worker_.start(*this);
	}

	void VenueWatcher::Stop() {
		std::lock_guard Lifecycle(LifecycleMutex_);
		if (!Running_)
			return;
		poco_notice(Logger(), "Stopping...");
		{
			std::lock_guard G(Mutex_);
			Running_ = false;
		}
		// Never hold Mutex_ while acquiring a receiver's registry lock.
		for (const auto &i : SerialNumbers_)
			StateReceiver()->DeRegister(i, this);
		DeviceStatusReceiver()->DeRegister(this);
		HealthReceiver()->DeRegister(this);
		Queue_.wakeUpAll();
		Worker_.join();
		Queue_.clear();
		{
			std::lock_guard G(Mutex_);
			APs_.clear();
		}
		poco_notice(Logger(), "Stopped...");
	}

	void VenueWatcher::run() {
		Utils::SetThreadName("venue-watch");
		while (Running_) {
			Poco::AutoPtr<Poco::Notification> Msg(Queue_.waitDequeueNotification(1000));
			if (!Msg || !Running_)
				continue;
			auto MsgContent = dynamic_cast<VenueMessage *>(Msg.get());
			if (MsgContent != nullptr) {
				try {
					std::shared_ptr<AP> ap;
					{
						std::lock_guard G(Mutex_);
						auto It = APs_.find(MsgContent->SerialNumber());
						if (It != end(APs_)) {
							ap = It->second;
						}
					}

					if (ap) {
						switch (MsgContent->Type()) {
							case VenueMessage::connection:
								ap->UpdateConnection(MsgContent->Payload());
								break;
							case VenueMessage::state:
								ap->UpdateStats(MsgContent->Payload(), Interval_.load());
								break;
							case VenueMessage::health:
								ap->UpdateHealth(MsgContent->Payload());
								break;
							default:
								break;
						}
					}
				} catch (const Poco::Exception &E) {
					Logger().log(E);
				} catch (...) {
				}
			} else {
			}
		}
	}

	void VenueWatcher::ModifySerialNumbers(const std::vector<uint64_t> &SerialNumbers) {
		std::lock_guard Lifecycle(LifecycleMutex_);
		if (!Running_)
			return;
		auto Devices = SerialNumbers;
		std::sort(Devices.begin(), Devices.end());
		Devices.erase(std::unique(Devices.begin(), Devices.end()), Devices.end());
		std::vector<uint64_t> ToRemove, ToAdd;
		{
			std::lock_guard G(Mutex_);
			std::set_difference(SerialNumbers_.begin(), SerialNumbers_.end(),
								Devices.begin(), Devices.end(), std::back_inserter(ToRemove));
			std::set_difference(Devices.begin(), Devices.end(),
								SerialNumbers_.begin(), SerialNumbers_.end(), std::back_inserter(ToAdd));
			// Preserve AP objects (and base statistics) for unchanged membership.
			for (const auto &i : ToRemove)
				APs_.erase(i);
			for (const auto &i : ToAdd)
				APs_[i] = std::make_shared<AP>(i, venue_id_, boardId_, Logger());
			SerialNumbers_ = Devices;
			if (APs_.empty())
				Queue_.clear();
		}
		// Dispatch holds a receiver lock then takes Mutex_. Do not invert that order.
		for (const auto &i : ToRemove)
			StateReceiver()->DeRegister(i, this);
		for (const auto &i : ToAdd)
			StateReceiver()->Register(i, this);
		HealthReceiver()->Register(Devices, this);
		DeviceStatusReceiver()->Register(Devices, this);
	}

	void VenueWatcher::GetDevices(std::vector<AnalyticsObjects::DeviceInfo> &DIL,
								 uint64_t offset, uint64_t limit) {
		std::lock_guard G(Mutex_);
		if (offset >= APs_.size())
			return;
		auto count = APs_.size() - static_cast<std::size_t>(offset);
		if (limit && limit < count)
			count = static_cast<std::size_t>(limit);
		DIL.reserve(DIL.size() + count);
		auto it = APs_.begin();
		// APs_ is ordered by numeric serial. Skip without copying AP snapshots.
		for (uint64_t i = 0; i < offset; ++i)
			++it;
		for (std::size_t i = 0; i < count; ++i, ++it)
			DIL.emplace_back(it->second->Info());
	}

} // namespace OpenWifi

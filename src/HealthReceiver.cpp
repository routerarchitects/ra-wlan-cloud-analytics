//
// Created by stephane bourque on 2022-03-15.
//

#include "HealthReceiver.h"
#include "TelemetryFilter.h"

#include <utility>
#include "VenueWatcher.h"
#include "fmt/core.h"
#include "framework/KafkaManager.h"
#include "framework/KafkaTopics.h"

namespace OpenWifi {
	int HealthReceiver::Start() {
		Running_ = true;
		Types::TopicNotifyFunction F = [this](const std::string &Key, const std::string &Payload) {
			this->HealthReceived(Key, Payload);
		};
		HealthWatcherId_ = KafkaManager()->RegisterTopicWatcher(KafkaTopics::HEALTHCHECK, F);
		Worker_.start(*this);
		return 0;
	}

	void HealthReceiver::Stop() {
		Running_ = false;
		KafkaManager()->UnregisterTopicWatcher(KafkaTopics::HEALTHCHECK, HealthWatcherId_);
		Queue_.wakeUpAll();
		Worker_.join();
		Queue_.clear();
	}

	void HealthReceiver::run() {
		Utils::SetThreadName("dev-health");
		while (Running_) {
			Poco::AutoPtr<Poco::Notification> Note(Queue_.waitDequeueNotification(1000));
			if (!Note || !Running_)
				continue;
			auto Msg = dynamic_cast<HealthMessage *>(Note.get());
			if (Msg == nullptr)
				continue;
			try {
				const auto Serial = TelemetryFilter::ParseSerial(Msg->Key());
				if (!Serial)
					continue;
				{
					std::lock_guard G(Mutex_);
					if (TelemetryFilter::FindDeviceWatcher(Notifiers_, *Serial) == Notifiers_.end())
						continue;
				}
				auto msg = nlohmann::json::parse(Msg->Payload());
				if (!msg.contains(uCentralProtocol::PAYLOAD))
					continue;
				std::lock_guard G(Mutex_);
				const auto It = TelemetryFilter::FindDeviceWatcher(Notifiers_, *Serial);
				if (Running_ && It != Notifiers_.end()) {
					auto Payload = std::make_shared<const nlohmann::json>(
						std::move(msg[uCentralProtocol::PAYLOAD]));
					// Keep the registry lock while using raw watcher pointers.
					for (auto W = It; W != Notifiers_.end(); ++W) {
						if (W->second.count(*Serial) != 0)
							W->first->PostHealth(*Serial, Payload);
					}
				}
			} catch (const Poco::Exception &E) {
				if (TelemetryFilter::ShouldReportReceiverError())
					Logger().log(E);
			} catch (...) {
				if (TelemetryFilter::ShouldReportReceiverError())
					poco_warning(Logger(), "Telemetry receiver processing failed; message discarded.");
			}
		}
	}

	void HealthReceiver::Register(const std::vector<uint64_t> &SerialNumber, VenueWatcher *VW) {
		std::lock_guard G(Mutex_);

		if (SerialNumber.empty()) {
			Notifiers_.erase(VW);
			if (Notifiers_.empty())
				Queue_.clear();
		} else {
			Notifiers_[VW] = std::set<uint64_t>(SerialNumber.begin(), SerialNumber.end());
		}
	}

	void HealthReceiver::DeRegister(VenueWatcher *VW) {
		std::lock_guard G(Mutex_);
		Notifiers_.erase(VW);
		if (Notifiers_.empty())
			Queue_.clear();
	}

	void HealthReceiver::HealthReceived(const std::string &Key, const std::string &Payload) {
		std::lock_guard G(Mutex_);
		if (!Running_ || Notifiers_.empty())
			return;
		const auto Serial = TelemetryFilter::ParseSerial(Key);
		if (!Serial || TelemetryFilter::FindDeviceWatcher(Notifiers_, *Serial) == Notifiers_.end())
			return;
		poco_trace(Logger(), fmt::format("Device({}): Health message.", Key));
		Queue_.enqueueNotification(new HealthMessage(Key, Payload));
	}
} // namespace OpenWifi

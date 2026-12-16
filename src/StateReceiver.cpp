//
// Created by stephane bourque on 2022-03-10.
//

#include "StateReceiver.h"
#include "TelemetryFilter.h"

#include <utility>
#include "VenueWatcher.h"
#include "fmt/core.h"
#include "framework/KafkaManager.h"
#include "framework/KafkaTopics.h"

namespace OpenWifi {

	int StateReceiver::Start() {
		Running_ = true;
		Types::TopicNotifyFunction F = [this](const std::string &Key, const std::string &Payload) {
			this->StateReceived(Key, Payload);
		};
		StateWatcherId_ = KafkaManager()->RegisterTopicWatcher(KafkaTopics::STATE, F);
		Worker_.start(*this);
		return 0;
	};

	void StateReceiver::Stop() {
		Running_ = false;
		KafkaManager()->UnregisterTopicWatcher(KafkaTopics::STATE, StateWatcherId_);
		Queue_.wakeUpAll();
		Worker_.join();
		Queue_.clear();
	};

	void StateReceiver::run() {
		Utils::SetThreadName("dev-state");
		while (Running_) {
			// Scope the notification to one iteration: release its payload before waiting.
			// Timed wait also covers a shutdown wakeup racing with entering the wait.
			Poco::AutoPtr<Poco::Notification> Note(Queue_.waitDequeueNotification(1000));
			if (!Note || !Running_)
				continue;
			auto Msg = dynamic_cast<StateMessage *>(Note.get());
			if (Msg == nullptr)
				continue;
			try {
				const auto Serial = TelemetryFilter::ParseSerial(Msg->Key());
				if (!Serial)
					continue;
				{
					std::lock_guard G(Mutex_);
					if (!TelemetryFilter::HasStateWatcher(Notifiers_, *Serial))
						continue;
				}
				auto msg = nlohmann::json::parse(Msg->Payload());
				if (!msg.contains(uCentralProtocol::PAYLOAD))
					continue;
				auto &payload = msg[uCentralProtocol::PAYLOAD];
				if (!payload.contains("state") || !payload.contains("serial") ||
					!payload["serial"].is_string())
					continue;
				// The Kafka key identifies the originating AP. Do not route a mismatched
				// payload to a different device's analytics board.
				if (TelemetryFilter::ParseSerial(payload["serial"].get<std::string>()) != Serial)
					continue;
				std::lock_guard G(Mutex_);
				const auto It = Notifiers_.find(*Serial);
				if (!Running_ || It == Notifiers_.end() || It->second.empty())
					continue;
				// Move the state out of the parsed message instead of deep-copying it.
				auto State = std::make_shared<const nlohmann::json>(std::move(payload["state"]));
				// Hold the registry lock while using raw watcher pointers. Stop/modify
				// never acquires a receiver lock while holding the watcher mutex.
				for (auto *Watcher : It->second)
					Watcher->PostState(*Serial, State);
			} catch (const Poco::Exception &E) {
				if (TelemetryFilter::ShouldReportReceiverError())
					Logger().log(E);
			} catch (...) {
				if (TelemetryFilter::ShouldReportReceiverError())
					poco_warning(Logger(), "Telemetry receiver processing failed; message discarded.");
			}
		}
	}

	void StateReceiver::StateReceived(const std::string &Key, const std::string &Payload) {
		std::lock_guard G(Mutex_);
		if (!Running_ || Notifiers_.empty())
			return;
		const auto Serial = TelemetryFilter::ParseSerial(Key);
		if (!Serial || !TelemetryFilter::HasStateWatcher(Notifiers_, *Serial))
			return;
		poco_trace(Logger(), fmt::format("Device({}): State message.", Key));
		Queue_.enqueueNotification(new StateMessage(Key, Payload));
	}

	void StateReceiver::Register(uint64_t SerialNumber, VenueWatcher *VW) {
		std::lock_guard G(Mutex_);
		auto &Watchers = Notifiers_[SerialNumber];
		if (std::find(Watchers.begin(), Watchers.end(), VW) == Watchers.end())
			Watchers.push_back(VW);
	}

	void StateReceiver::DeRegister(uint64_t SerialNumber, VenueWatcher *VW) {
		std::lock_guard G(Mutex_);
		const auto It = Notifiers_.find(SerialNumber);
		if (It == Notifiers_.end())
			return;
		It->second.remove(VW);
		if (It->second.empty())
			Notifiers_.erase(It);
		// Only clear when no monitored device remains; all queued work is obsolete.
		if (Notifiers_.empty())
			Queue_.clear();
	}

} // namespace OpenWifi

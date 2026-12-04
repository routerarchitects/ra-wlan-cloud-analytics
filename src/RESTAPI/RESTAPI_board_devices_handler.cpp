//
// Created by stephane bourque on 2022-03-14.
//

#include "RESTAPI_board_devices_handler.h"
#include "StorageService.h"
#include "VenueCoordinator.h"
#include <charconv>

namespace OpenWifi {
	void RESTAPI_board_devices_handler::DoGet() {

		auto id = GetBinding("id", "");

		if (id.empty()) {
			return BadRequest(RESTAPI::Errors::MissingUUID);
		}

		AnalyticsObjects::BoardInfo BI;
		if (!StorageService()->BoardsDB().GetRecord("id", id, BI)) {
			return NotFound();
		}

		// Pagination is opt-in so the existing OWPROV UI can still fetch all APs.
		uint64_t offset = 0, limit = 0;
		bool seenOffset = false, seenLimit = false;
		for (const auto &[name, value] : Parameters_) {
			if (name != "offset" && name != "limit")
				continue;
			auto &seen = name == "offset" ? seenOffset : seenLimit;
			auto &number = name == "offset" ? offset : limit;
			if (seen || value.empty())
				return BadRequest(RESTAPI::Errors::MissingOrInvalidParameters);
			seen = true;
			const auto *end = value.data() + value.size();
			const auto parsed = std::from_chars(value.data(), end, number);
			if (parsed.ec != std::errc{} || parsed.ptr != end)
				return BadRequest(RESTAPI::Errors::MissingOrInvalidParameters);
		}
		if (seenLimit && (!limit || limit > 1000))
			return BadRequest(RESTAPI::Errors::MissingOrInvalidParameters);
		if (seenOffset && !seenLimit)
			limit = 1000;

		AnalyticsObjects::DeviceInfoList DIL;
		VenueCoordinator()->GetDevices(id, DIL, offset, limit);
		Poco::JSON::Object Answer;
		DIL.to_json(Answer);
		DIL.devices.clear();
		return ReturnObject(Answer);
	}
} // namespace OpenWifi
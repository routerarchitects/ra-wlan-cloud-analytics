//
// Created by stephane bourque on 2022-03-11.
//

#include "RESTAPI_board_list_handler.h"
#include "RESTAPI/RESTAPI_analytics_db_helpers.h"
#include "StorageService.h"
#include "BoardVenuePolicy.h"

namespace OpenWifi {
	void RESTAPI_board_list_handler::DoGet() {
		auto forVenue = GetParameter("forVenue", "");

		if (!forVenue.empty()) {
			if (!BoardVenuePolicy::NormalizeUUID(forVenue))
				return BadRequest(RESTAPI::Errors::MissingOrInvalidParameters);
			std::vector<AnalyticsObjects::BoardInfo> Boards;
			if (!BoardVenuePolicy::FindBoards(DB_, forVenue, false, Boards))
				return InternalError(RESTAPI::Errors::InternalError);
			return ReturnObject("boards", Boards);
		}

		return ListHandler<BoardsDB>("boards", DB_, *this);
	}

} // namespace OpenWifi
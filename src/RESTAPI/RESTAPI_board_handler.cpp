//
// Created by stephane bourque on 2022-03-11.
//

#include "RESTAPI_board_handler.h"
#include "VenueCoordinator.h"
#include "BoardVenuePolicy.h"
#include "sdks/SDK_prov.h"
#include <mutex>

namespace OpenWifi {
	namespace {
		bool ParseSingleVenue(const Poco::JSON::Object::Ptr &Raw,
							  AnalyticsObjects::BoardInfo &Board) {
			try {
				if (!Raw->isArray("venueList")) return false;
				const auto List = Raw->getArray("venueList");
				if (!List || List->size() != 1) return false;
				AnalyticsObjects::VenueInfo Venue;
				// Parse the nested record explicitly: generic vector parsing ignores
				// the return value of VenueInfo::from_json().
				if (!Venue.from_json(List->getObject(0)) ||
					!BoardVenuePolicy::NormalizeUUID(Venue.id) || Venue.interval == 0)
					return false;
				Board.venueList = {Venue};
				return true;
			} catch (...) {
				return false;
			}
		}
	} // namespace

	void RESTAPI_board_handler::BoardConflict(const std::string &Reason) {
		PrepareResponse(Poco::Net::HTTPResponse::HTTP_CONFLICT);
		Poco::JSON::Object Error;
		Error.set("ErrorCode", 409);
		Error.set("ErrorDescription", Reason);
		Poco::JSON::Stringifier::stringify(Error, Response->send());
	}
	void RESTAPI_board_handler::BoardVenueChangeRejected() {
		PrepareResponse(Poco::Net::HTTPResponse::HTTP_BAD_REQUEST);
		Poco::JSON::Object Error;
		Error.set("ErrorCode", 400);
		Error.set("ErrorDescription", "The venue associated with an analytics board cannot be changed.");
		Poco::JSON::Stringifier::stringify(Error, Response->send());
	}

	void RESTAPI_board_handler::DoGet() {
		auto id = GetBinding("id", "");
		if (id.empty()) {
			return BadRequest(RESTAPI::Errors::MissingUUID);
		}

		AnalyticsObjects::BoardInfo B;
		if (!StorageService()->BoardsDB().GetRecord("id", id, B)) {
			return NotFound();
		}

		Poco::JSON::Object Answer;
		B.to_json(Answer);
		return ReturnObject(Answer);
	}

	void RESTAPI_board_handler::DoDelete() {
		auto id = GetBinding("id", "");
		if (id.empty()) {
			return BadRequest(RESTAPI::Errors::MissingUUID);
		}

		// Release the API mutation mutex before taking any coordinator lock.
		{
			std::lock_guard Guard(BoardVenuePolicy::MutationMutex);
			AnalyticsObjects::BoardInfo B;
			if (!DB_.GetRecord("id", id, B))
				return NotFound();
			// Remove the durable board before deregistration.
			if (!StorageService()->BoardsDB().DeleteRecord("id", id))
				return InternalError(RESTAPI::Errors::InternalError);
		}
		VenueCoordinator()->StopBoard(id);
		StorageService()->TimePointsDB().DeleteBoard(id);
		return OK();
	}

	void RESTAPI_board_handler::DoPost() {
		auto id = GetBinding("id", "");
		if (id != "0")
			return BadRequest(RESTAPI::Errors::MissingOrInvalidParameters);

		const auto &RawObject = ParsedBody_;
		AnalyticsObjects::BoardInfo NewObject;
		if (!NewObject.from_json(RawObject) || !ParseSingleVenue(RawObject, NewObject))
			return BadRequest(RESTAPI::Errors::InvalidJSONDocument,
				"Exactly one valid venue UUID and a positive interval are required");

		const auto &VenueId = NewObject.venueList.front().id;
		bool VenueExists = false;
		// Validate with the requesting user's credentials, outside the write mutex.
		if (!SDK::Prov::Venue::Exists(this, VenueId, VenueExists))
			return InternalError(RESTAPI::Errors::InternalError);
		if (!VenueExists)
			return BadRequest(RESTAPI::Errors::VenueMustExist);

		ProvObjects::CreateObjectInfo(RawObject, UserInfo_.userinfo, NewObject.info);
		std::unique_lock Guard(BoardVenuePolicy::MutationMutex);
		std::vector<AnalyticsObjects::BoardInfo> Matches;
		if (!BoardVenuePolicy::FindBoards(DB_, VenueId, true, Matches))
			return InternalError(RESTAPI::Errors::InternalError);
		auto ReuseOrConflict = [&]() {
			if (Matches.size() == 1 &&
				BoardVenuePolicy::SameConfiguration(Matches.front(), NewObject)) {
				Poco::JSON::Object Answer;
				Matches.front().to_json(Answer);
				Guard.unlock();
				return ReturnObject(Answer);
			}
			return BoardConflict("Venue already has a board; use PUT or reconcile duplicates");
		};
		if (!Matches.empty()) return ReuseOrConflict();

		if (!DB_.CreateRecord(NewObject)) {
			// A DB unique constraint can reject a concurrent writer in another
			// instance. Re-read to distinguish a conflict/retry from a DB failure.
			if (BoardVenuePolicy::FindBoards(DB_, VenueId, true, Matches) && !Matches.empty())
				return ReuseOrConflict();
			return InternalError(RESTAPI::Errors::RecordNotCreated);
		}
		Guard.unlock();
		VenueCoordinator()->AddBoard(NewObject.info.id);
		Poco::JSON::Object Answer;
		NewObject.to_json(Answer);
		return ReturnObject(Answer);
	}

	void RESTAPI_board_handler::DoPut() {
		auto id = GetBinding("id", "");
		if (id.empty()) return BadRequest(RESTAPI::Errors::MissingUUID);
		const auto &RawObject = ParsedBody_;
		AnalyticsObjects::BoardInfo NewObject;
		if (!NewObject.from_json(RawObject))
			return BadRequest(RESTAPI::Errors::InvalidJSONDocument);
		const bool HasVenue = RawObject->has("venueList");
		if (HasVenue) {
			if (!ParseSingleVenue(RawObject, NewObject))
				return BadRequest(RESTAPI::Errors::InvalidJSONDocument,
					"Exactly one valid venue UUID and a positive interval are required");
			// Reject reassignment even when the requested venue does not exist.
			AnalyticsObjects::BoardInfo Snapshot;
			if (!DB_.GetRecord("id", id, Snapshot)) return NotFound();
			if (!BoardVenuePolicy::CanUpdateVenue(Snapshot, NewObject))
				return BoardVenueChangeRejected();
			bool VenueExists = false;
			if (!SDK::Prov::Venue::Exists(this, NewObject.venueList.front().id, VenueExists))
				return InternalError(RESTAPI::Errors::InternalError);
			if (!VenueExists) return BadRequest(RESTAPI::Errors::VenueMustExist);
		}

		std::unique_lock Guard(BoardVenuePolicy::MutationMutex);
		AnalyticsObjects::BoardInfo Existing;
		if (!DB_.GetRecord("id", id, Existing)) return NotFound();
		// Recheck under the mutation lock; the earlier read was only a preflight.
		if (!BoardVenuePolicy::ApplyVenueUpdate(Existing, NewObject, HasVenue))
			return BoardVenueChangeRejected();
		if (HasVenue) {
			std::vector<AnalyticsObjects::BoardInfo> Matches;
			const auto &VenueId = NewObject.venueList.front().id;
			if (!BoardVenuePolicy::FindBoards(DB_, VenueId, true, Matches))
				return InternalError(RESTAPI::Errors::InternalError);
			if (std::any_of(Matches.begin(), Matches.end(), [&](const auto &B) {
					return B.info.id != id;
				}))
				return BoardConflict("Venue already has another board");
		}
		ProvObjects::UpdateObjectInfo(RawObject, UserInfo_.userinfo, Existing.info);
		if (!DB_.UpdateRecord("id", Existing.info.id, Existing)) {
			if (HasVenue) {
				std::vector<AnalyticsObjects::BoardInfo> Matches;
				if (BoardVenuePolicy::FindBoards(DB_, Existing.venueList.front().id, true, Matches) &&
					std::any_of(Matches.begin(), Matches.end(), [&](const auto &B) { return B.info.id != id; }))
					return BoardConflict("Venue already has another board");
			}
			return InternalError(RESTAPI::Errors::RecordNotUpdated);
		}
		AnalyticsObjects::BoardInfo NewBoard;
		if (!DB_.GetRecord("id", id, NewBoard))
			return InternalError(RESTAPI::Errors::RecordNotUpdated);
		Guard.unlock();
		VenueCoordinator()->UpdateBoard(id);
		Poco::JSON::Object Answer;
		NewBoard.to_json(Answer);
		return ReturnObject(Answer);
	}
} // namespace OpenWifi

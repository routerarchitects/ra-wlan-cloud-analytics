//
// Created by stephane bourque on 2022-03-11.
//

#pragma once

#include "RESTObjects/RESTAPI_AnalyticsObjects.h"
#include "framework/orm.h"

namespace OpenWifi {
	typedef Poco::Tuple<std::string, std::string, std::string, std::string, uint64_t, uint64_t,
						std::string>
		BoardDBRecordType;

	class BoardsDB : public ORM::DB<BoardDBRecordType, AnalyticsObjects::BoardInfo> {
	  public:
		BoardsDB(OpenWifi::DBType T, Poco::Data::SessionPool &P, Poco::Logger &L);
		// Success includes an empty result; unlike generic GetRecords, errors are distinct.
		bool GetRetentionPage(const std::string &AfterId, uint64_t Limit, RecordVec &Records);
		virtual ~BoardsDB(){};

	  private:
		bool Upgrade(uint32_t from, uint32_t &to) override;
	};
} // namespace OpenWifi

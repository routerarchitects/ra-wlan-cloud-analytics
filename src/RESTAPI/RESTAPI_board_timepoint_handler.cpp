//
// Created by stephane bourque on 2022-03-21.
//

#include "RESTAPI_board_timepoint_handler.h"
#include "StorageService.h"
#include "TimepointGrouping.h"
#include "TimepointResponse.h"
#include "TimepointRequestLimit.h"
#include "framework/MicroServiceFuncs.h"

#include <algorithm>
#include <charconv>
#include <exception>
#include <limits>

namespace OpenWifi {
	using split_points = TimepointGrouping::Groups<AnalyticsObjects::DeviceTimePoint>;

	template <typename X, typename M>
	void AverageAPData(X T, const std::vector<M> &Values, AnalyticsObjects::AveragePoint &P) {
		if (Values.empty())
			return;
		double sum = 0.0;
		P.min = P.max = Values.front()->ap_data.*T;
		for (const auto &v : Values) {
			const double sample = v->ap_data.*T;
			sum += sample;
			// Zero is a real sample, as it is in the average.
			P.min = std::min(P.min, sample);
			P.max = std::max(P.max, sample);
		}
		P.avg = sum / (double)Values.size();
	}

	template <typename X, typename M>
	void AverageRadioData(X T, const std::vector<M> &Values, AnalyticsObjects::AveragePoint &P) {
		if (Values.empty())
			return;
		double sum = 0.0;
		uint32_t num_values = 0;
		for (const auto &value : Values) {
			for (const auto &radio : value->radio_data) {
				const double sample = radio.*T;
				if (num_values == 0)
					P.min = P.max = sample;
				++num_values;
				sum += sample;
				P.min = std::min(P.min, sample);
				P.max = std::max(P.max, sample);
			}
		}
		if (num_values)
			P.avg = sum / (double)num_values;
		else
			P.avg = 0.0;
	}

	static void NewSort(const AnalyticsObjects::DeviceTimePointList &l, split_points &sp) {
		sp = TimepointGrouping::Build(l.points);
	}

	void RESTAPI_board_timepoint_handler::DoGet() {
		auto id = GetBinding("id", "");
		if (id.empty() || !Utils::ValidUUID(id)) {
			return BadRequest(RESTAPI::Errors::MissingUUID);
		}

		AnalyticsObjects::BoardInfo B;
		if (!StorageService()->BoardsDB().GetRecord("id", id, B)) {
			return NotFound();
		}

		auto fromDate = GetParameter("fromDate", 0);
		auto endDate = GetParameter("endDate", 0);
		const auto maximum = TimepointRequestLimit::ParseMaximum(
			MicroServiceConfigGetString("openwifi.restapi.timepoints.maxrecords", "1000"));
		if (!maximum) {
			poco_error(Logger(), "Invalid openwifi.restapi.timepoints.maxrecords; expected an integer >= 1000.");
			return InternalError(RESTAPI::Errors::InternalError);
		}
		// Read the actual URI query parameters, not HTTP headers or QB_ defaults.
		const auto requested = TimepointRequestLimit::Resolve(Parameters_, *maximum);
		if (!requested)
			return BadRequest(RESTAPI::Errors::MissingOrInvalidParameters,
				fmt::format("Specify at most one of maxRecords or limit, between 1 and {}", *maximum));
		const auto maxRecords = *requested;

		auto statsOnly = GetBoolParameter("statsOnly");
		auto pointsOnly = GetBoolParameter("pointsOnly");
		auto pointsStatsOnly = GetBoolParameter("pointsStatsOnly");

		if (statsOnly) {
			AnalyticsObjects::DeviceTimePointStats DTPS;
			Poco::JSON::Object Answer;
			if (!DB_.GetStats(id, DTPS))
				return InternalError(RESTAPI::Errors::InternalError);
			DTPS.to_json(Answer);
			return ReturnObject(Answer);
		}

		AnalyticsObjects::DeviceTimePointList Points;
		auto LatestPerDevice = GetBoolParameter("LatestPerDevice", false);
		if (!StorageService()->TimePointsDB().SelectRecords(id, fromDate, endDate, maxRecords,
																	 LatestPerDevice, Points.points))
			return InternalError(RESTAPI::Errors::InternalError);
		split_points sp;
		NewSort(Points, sp);

		// Keep only the compact calculated statistics, not another JSON tree.
		std::vector<AnalyticsObjects::DeviceTimePointAnalysis> stats;
		//  calculate the stats for each time slot
		if (!pointsOnly) {
			stats.reserve(sp.size());
			for (const auto &point_list : sp) {
				AnalyticsObjects::DeviceTimePointAnalysis DTPA;

				if (point_list.empty())
					continue;

				DTPA.timestamp = point_list.front()->timestamp;
				AverageAPData(&AnalyticsObjects::APTimePoint::tx_bytes_bw, point_list,
							  DTPA.tx_bytes_bw);
				AverageAPData(&AnalyticsObjects::APTimePoint::rx_bytes_bw, point_list,
							  DTPA.rx_bytes_bw);
				AverageAPData(&AnalyticsObjects::APTimePoint::rx_dropped_pct, point_list,
							  DTPA.rx_dropped_pct);
				AverageAPData(&AnalyticsObjects::APTimePoint::tx_dropped_pct, point_list,
							  DTPA.tx_dropped_pct);
				AverageAPData(&AnalyticsObjects::APTimePoint::rx_packets_bw, point_list,
							  DTPA.rx_packets_bw);
				AverageAPData(&AnalyticsObjects::APTimePoint::tx_packets_bw, point_list,
							  DTPA.tx_packets_bw);
				AverageAPData(&AnalyticsObjects::APTimePoint::rx_errors_pct, point_list,
							  DTPA.rx_errors_pct);
				AverageAPData(&AnalyticsObjects::APTimePoint::tx_errors_pct, point_list,
							  DTPA.tx_errors_pct);

				AverageRadioData(&AnalyticsObjects::RadioTimePoint::noise, point_list, DTPA.noise);
				AverageRadioData(&AnalyticsObjects::RadioTimePoint::temperature, point_list,
								 DTPA.temperature);
				AverageRadioData(&AnalyticsObjects::RadioTimePoint::tx_power, point_list,
								 DTPA.tx_power);
				AverageRadioData(&AnalyticsObjects::RadioTimePoint::active_pct, point_list,
								 DTPA.active_pct);
				AverageRadioData(&AnalyticsObjects::RadioTimePoint::busy_pct, point_list,
								 DTPA.busy_pct);
				AverageRadioData(&AnalyticsObjects::RadioTimePoint::receive_pct, point_list,
								 DTPA.receive_pct);
				AverageRadioData(&AnalyticsObjects::RadioTimePoint::transmit_pct, point_list,
								 DTPA.transmit_pct);

				stats.emplace_back(std::move(DTPA));
			}
		}

		bool pointsReleased = false;
		const auto releasePoints = [&] {
			if (pointsReleased)
				return;
			// Drop the non-owning index before releasing its backing records.
			split_points{}.swap(sp);
			std::vector<AnalyticsObjects::DeviceTimePoint>{}.swap(Points.points);
			pointsReleased = true;
		};
		if (pointsStatsOnly)
			releasePoints();

		const auto serialize = [](std::ostream &out, const auto &value) {
			Poco::JSON::Object object;
			value.to_json(object);
			object.stringify(out);
		};
		const auto write = [&](std::ostream &out) {
			TimepointResponse::Write(out, sp, stats, !pointsStatsOnly, !pointsOnly,
									 serialize, releasePoints);
		};

		// Match ReturnObject's headers and gzip negotiation, without constructing
		// a response-wide DOM or a response-wide serialized string.
		try {
			PrepareResponse();
			const auto encoding = Request->find("Accept-Encoding");
			const bool gzip = encoding != Request->end() &&
				(encoding->second.find("gzip") != std::string::npos ||
				 encoding->second.find("compress") != std::string::npos);
			if (gzip)
				Response->set("Content-Encoding", "gzip");
			std::ostream &out = Response->send();
			if (gzip) {
				Poco::DeflatingOutputStream deflater(out, Poco::DeflatingStreamBuf::STREAM_GZIP);
				write(deflater);
				deflater.close();
				TimepointResponse::CheckOutput(deflater);
			} else {
				write(out);
			}
			out.flush();
			TimepointResponse::CheckOutput(out);
		} catch (const std::exception &e) {
			poco_error(Logger(), fmt::format("Timepoint response failed tid={}: {}", TransactionId_, e.what()));
			if (!Response->sent()) {
				Response->erase("Content-Encoding");
				return InternalError(RESTAPI::Errors::InternalError);
			}
			// HTTP status is already committed. Never append an error object to
			// partial JSON or attempt another response. Close this connection.
			Response->setKeepAlive(false);
		}
	}

	void RESTAPI_board_timepoint_handler::DoDelete() {
		auto id = GetBinding("id", "");
		if (id.empty() || !Utils::ValidUUID(id)) {
			return BadRequest(RESTAPI::Errors::MissingUUID);
		}

		AnalyticsObjects::BoardInfo B;
		if (!StorageService()->BoardsDB().GetRecord("id", id, B)) {
			return NotFound();
		}

		// Reject missing, malformed, duplicate or reversed bounds instead of
		// treating them as an omitted date and deleting more data than requested.
		uint64_t fromDate = 0, endDate = 0;
		bool seenFrom = false, seenEnd = false;
		for (const auto &[Name, Value] : Parameters_) {
			if (Name != "fromDate" && Name != "endDate")
				continue;
			auto &Date = Name == "fromDate" ? fromDate : endDate;
			auto &Seen = Name == "fromDate" ? seenFrom : seenEnd;
			if (Seen || Value.empty())
				return BadRequest(RESTAPI::Errors::MissingOrInvalidParameters);
			Seen = true;
			const auto *End = Value.data() + Value.size();
			const auto Result = std::from_chars(Value.data(), End, Date);
			if (Result.ec != std::errc{} || Result.ptr != End ||
				Date > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
				return BadRequest(RESTAPI::Errors::MissingOrInvalidParameters);
		}
		if ((!fromDate && !endDate) || (fromDate && endDate && fromDate > endDate))
			return BadRequest(RESTAPI::Errors::MissingOrInvalidParameters);

		if (!StorageService()->TimePointsDB().DeleteTimeLine(id, fromDate, endDate))
			return InternalError(RESTAPI::Errors::CouldNotBeDeleted);
		return OK();
	}

} // namespace OpenWifi
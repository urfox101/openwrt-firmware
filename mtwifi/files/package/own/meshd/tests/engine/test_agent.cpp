// One agent, and in place of the controller a unit whose messages are written by hand.
#include <gtest/gtest.h>

#include "topology.hpp"
#include "world.hpp"

using namespace sim;

namespace {

const MacAddr kPhone = mac(200), kOther = mac(201);

class AgentTest : public ::testing::Test {
protected:
	AgentTest() {
		world.connect(boss, unit);
		world.connect(stranger, unit);
		for (std::size_t r = 0; r < 2; ++r) unit.radio.set_networks(r, {bss("Home", "")});
		world.start_agent(unit, boss.al_mac);
		world.run(1s);
		boss.heard.clear();
	}
	// Sends and returns the answers of that type.
	std::vector<Cmdu> ask(Cmdu cmdu, MessageType answer, Unit* from = nullptr) {
		auto& sender = from != nullptr ? *from : boss;
		sender.heard.clear();
		sender.al.send(unit.al_mac, std::move(cmdu), world.now);
		world.run(300ms);
		return sender.take(answer);
	}
	static Cmdu message(MessageType type) { return {type, 0, {}}; }
	Cmdu steer(const MacAddr& station) {
		tlv::SteeringRequest request;
		request.bssid = unit.radio.bssid(1);
		request.stations = {station};
		request.targets = {{mac(50), 115, 44}};
		return message(MessageType::client_steering_request).add(request);
	}
	Cmdu block(const MacAddr& station, std::uint16_t seconds) {
		return message(MessageType::client_association_control).add(tlv::AssociationControl{unit.radio.bssid(1), false, seconds, {station}});
	}
	Cmdu wish(std::size_t radio, std::uint8_t op_class, std::vector<std::uint8_t> channels) {
		return message(MessageType::channel_selection_request)
		    .add(tlv::ChannelPreference{unit.radio.info[radio].ruid, {{op_class, std::move(channels), 14, 0}}});
	}
	int channel_code(const Cmdu& request, Unit* from = nullptr) {
		const auto answers = ask(request, MessageType::channel_selection_response, from);
		if (answers.empty()) return -1;
		return answers[0].find<tlv::ChannelSelectionResponse>().value().code;
	}

	World world;
	Unit& boss{world.add()};
	Unit& unit{world.add()};
	Unit& stranger{world.add()};
};

TEST_F(AgentTest, DescribesItself) {
	unit.radio.join(kPhone, unit.radio.bssid(1)).connected_seconds = 77;
	const auto answers = ask(message(MessageType::topology_query), MessageType::topology_response);
	ASSERT_EQ(answers.size(), 1U);
	EXPECT_EQ(answers[0].find<tlv::DeviceInformation>()->al_mac, unit.al_mac);
	EXPECT_EQ(answers[0].find<tlv::DeviceInformation>()->interfaces.size(), 4U);
	EXPECT_EQ(answers[0].find<tlv::OperationalBss>()->radios.size(), 2U);
	const auto clients = answers[0].find<tlv::AssociatedClients>();
	ASSERT_EQ(clients->bss.size(), 1U);
	EXPECT_EQ(clients->bss[0].clients[0].seconds, 77);
	EXPECT_EQ(answers[0].all<tlv::Neighbors1905>().size(), 2U);
}

TEST_F(AgentTest, AnswersQuestions) {
	unit.radio.join(kPhone, unit.radio.bssid(1), -60);
	const auto capability = ask(message(MessageType::ap_capability_query), MessageType::ap_capability_report);
	ASSERT_EQ(capability.size(), 1U);
	EXPECT_EQ(capability[0].all<tlv::RadioBasicCapabilities>().size(), 2U);
	EXPECT_EQ(capability[0].all<tlv::HtCapabilities>().size(), 2U);
	const auto preference = ask(message(MessageType::channel_preference_query), MessageType::channel_preference_report);
	ASSERT_EQ(preference.size(), 1U);
	EXPECT_EQ(preference[0].all<tlv::ChannelPreference>()[1].entries.size(), 2U);  // 118 and 121
	const auto links = ask(message(MessageType::link_metric_query).add(tlv::LinkMetricQuery{}), MessageType::link_metric_response);
	ASSERT_EQ(links.size(), 1U);
	EXPECT_EQ(links[0].all<tlv::TxLinkMetric>().size(), 2U);
	EXPECT_EQ(links[0].all<tlv::RxLinkMetric>().size(), 2U);
	const auto unknown = ask(message(MessageType::link_metric_query).add(tlv::LinkMetricQuery{mac(99), 2}), MessageType::link_metric_response);
	ASSERT_EQ(unknown.size(), 1U);
	EXPECT_TRUE(unknown[0].find<tlv::LinkMetricResult>());

	const auto metrics = ask(message(MessageType::ap_metrics_query).add(tlv::ApMetricQuery{{unit.radio.bssid(1)}}), MessageType::ap_metrics_response);
	ASSERT_EQ(metrics.size(), 1U);
	EXPECT_EQ(metrics[0].find<tlv::ApMetrics>()->station_count, 1);
	EXPECT_EQ(rcpi_to_dbm(metrics[0].find<tlv::StationLinkMetrics>()->entries.at(0).uplink_rcpi), -60);
	const auto station = ask(message(MessageType::sta_metrics_query).add(tlv::StationMac{kPhone}), MessageType::sta_metrics_response);
	ASSERT_EQ(station.size(), 1U);
	EXPECT_FALSE(station[0].find<tlv::ErrorCode>());
	const auto nobody = ask(message(MessageType::sta_metrics_query).add(tlv::StationMac{kOther}), MessageType::sta_metrics_response);
	ASSERT_EQ(nobody.size(), 1U);
	EXPECT_EQ(nobody[0].find<tlv::ErrorCode>()->reason, 2);
	const auto client =
	    ask(message(MessageType::client_capability_query).add(tlv::ClientInfo{unit.radio.bssid(1), kPhone}), MessageType::client_capability_report);
	ASSERT_EQ(client.size(), 1U);
	EXPECT_TRUE(client[0].find<tlv::ClientCapability>()->success);
}

TEST_F(AgentTest, KeepsMetricsMessagesShort) {
	for (std::uint8_t i = 0; i < 120; ++i) unit.radio.join(mac(220, i), unit.radio.bssid(1));
	std::size_t longest{0};
	world.sniff = [&longest](const Bytes& payload) {
		if (decode_header(payload)->type == MessageType::ap_metrics_response) {
			longest = std::max(longest, payload.size());
			EXPECT_TRUE(decode_header(payload)->last && decode_header(payload)->fragment == 0);
		}
	};
	const auto answers =
	    ask(message(MessageType::ap_metrics_query).add(tlv::ApMetricQuery{{unit.radio.bssid(0), unit.radio.bssid(1)}}), MessageType::ap_metrics_response);
	std::size_t stations{0};
	for (const auto& answer : answers) {
		EXPECT_TRUE(answer.find<tlv::ApMetrics>());
		stations += answer.all<tlv::StationLinkMetrics>().size();
	}
	EXPECT_EQ(stations, 120U);
	EXPECT_LE(longest, kMaxCmduSize);
}

TEST_F(AgentTest, PolicyStartsReports) {
	unit.radio.join(kPhone, unit.radio.bssid(1), -60);
	tlv::MetricReportingPolicy policy;
	policy.interval_seconds = 5;
	policy.radios = {{unit.radio.info[1].ruid, dbm_to_rcpi(-70), 4, 0, true, true}};
	const auto order = message(MessageType::policy_config_request).add(policy);
	EXPECT_TRUE(ask(order, MessageType::operating_channel_report, &stranger).empty());
	EXPECT_TRUE(boss.take(MessageType::ap_metrics_response).empty());
	const auto channels = ask(order, MessageType::operating_channel_report);
	ASSERT_EQ(channels.size(), 1U);
	EXPECT_EQ(channels[0].all<tlv::OperatingChannelReport>()[1].entries.at(0).channel, 36);
	boss.heard.clear();
	world.run(20s);
	EXPECT_NEAR(static_cast<double>(boss.take(MessageType::ap_metrics_response).size()), 8, 2);  // two networks each time
	EXPECT_TRUE(boss.take(MessageType::sta_metrics_response).empty());
	unit.radio.clients[0].signal_dbm = -80;
	world.run(5s);
	EXPECT_EQ(boss.take(MessageType::sta_metrics_response).size(), 1U);
}

TEST_F(AgentTest, ChannelSelection) {
	EXPECT_EQ(channel_code(wish(1, 115, {44})), 0);
	ASSERT_EQ(unit.radio.channels.size(), 1U);
	EXPECT_EQ(unit.radio.channels[0].second, 44);
	EXPECT_EQ(channel_code(wish(1, 115, {44})), 0);  // already there
	EXPECT_EQ(channel_code(wish(1, 118, {52})), 1);
	EXPECT_EQ(channel_code(wish(1, 121, {100})), 1);
	EXPECT_EQ(channel_code(wish(1, 128, {58})), 1);
	EXPECT_EQ(channel_code(wish(1, 125, {165})), 1);  // not operable
	EXPECT_EQ(channel_code(wish(1, 81, {1})), 1);     // other band
	EXPECT_EQ(channel_code(wish(1, 200, {7})), 1);
	EXPECT_EQ(channel_code(wish(0, 81, {11}), &stranger), -1);
	EXPECT_EQ(unit.radio.channels.size(), 1U);
	unit.radio.join(mac(9, 9, 9), unit.radio.bssid(1)).is_backhaul = true;
	EXPECT_EQ(channel_code(wish(1, 115, {36})), 3);
	EXPECT_EQ(channel_code(wish(0, 81, {11})), 0);
	EXPECT_EQ(unit.radio.channels.size(), 2U);
}

TEST_F(AgentTest, OwnUplinkAlsoHoldsTheChannel) {
	Port uplink;
	uplink.name = "apclix0";
	uplink.mac = mac(77);
	uplink.wireless = uplink.station = true;
	uplink.channel = 36;
	unit.list.push_back(uplink);
	EXPECT_EQ(channel_code(wish(1, 115, {44})), 3);
}

TEST_F(AgentTest, SteersOnOrder) {
	unit.radio.join(kPhone, unit.radio.bssid(1));
	EXPECT_TRUE(ask(steer(kPhone), MessageType::ack, &stranger).empty());
	EXPECT_TRUE(unit.radio.btm.empty());

	boss.heard.clear();
	auto order = steer(kPhone);
	order.mid = 4711;
	boss.al.send(unit.al_mac, order, world.now);
	world.run(1500ms);
	boss.al.send(unit.al_mac, order, world.now);  // repeated, as if the ack was lost
	world.run(300ms);
	ASSERT_EQ(unit.radio.btm.size(), 1U);
	EXPECT_EQ(unit.radio.btm[0].targets.at(0).bssid, mac(50));
	unit.radio.emit(BtmResponse{kPhone, unit.radio.bssid(1), 0, mac(50)});
	unit.radio.emit(BtmResponse{kPhone, unit.radio.bssid(1), 0, mac(50)});  // nobody asked
	world.run(300ms);
	const auto reports = boss.take(MessageType::client_steering_btm_report);
	ASSERT_EQ(reports.size(), 1U);
	EXPECT_EQ(reports[0].find<tlv::SteeringBtmReport>()->target, mac(50));

	ask(steer(kPhone), MessageType::ack);
	world.run(6s);
	unit.radio.emit(BtmResponse{kPhone, unit.radio.bssid(1), 0, mac(50)});  // too late
	world.run(300ms);
	EXPECT_TRUE(boss.take(MessageType::client_steering_btm_report).empty());
}

TEST_F(AgentTest, AckNamesUnknownStations) {
	auto order = steer(kOther);
	order.mid = 99;
	boss.al.send(unit.al_mac, order, world.now, true);
	world.run(300ms);
	const auto acks = boss.take(MessageType::ack);
	ASSERT_EQ(acks.size(), 1U);
	EXPECT_EQ(acks[0].find<tlv::ErrorCode>()->reason, 2);
	EXPECT_EQ(acks[0].find<tlv::ErrorCode>()->station, kOther);
}

TEST_F(AgentTest, NeverTouchesABackhaulStation) {
	unit.radio.join(kPhone, unit.radio.bssid(1)).is_backhaul = true;
	ask(steer(kPhone), MessageType::ack);
	ask(block(kPhone, 60), MessageType::ack);
	unit.radio.clients.clear();  // away for a moment
	ask(block(kPhone, 60), MessageType::ack);
	EXPECT_TRUE(unit.radio.btm.empty());
	EXPECT_TRUE(unit.radio.blocked.empty());
}

TEST_F(AgentTest, BlocksForALimitedTimeOnly) {
	ask(block(kPhone, 60), MessageType::ack, &stranger);
	EXPECT_TRUE(unit.radio.blocked.empty());
	ask(block(kPhone, 60000), MessageType::ack);
	ASSERT_EQ(unit.radio.blocked.size(), 1U);
	EXPECT_EQ(unit.radio.blocked[0].second, 600s);
	boss.powered = false;
	world.run(598s);
	EXPECT_TRUE(unit.radio.unblocked.empty());
	world.run(3s);
	EXPECT_EQ(unit.radio.unblocked.size(), 1U);
}

TEST_F(AgentTest, BeaconReportOrEmptyReport) {
	tlv::BeaconMetricsQuery query;
	query.station = kPhone;
	query.op_class = 115;
	query.channel = 44;
	const auto order = message(MessageType::beacon_metrics_query).add(query);
	ask(order, MessageType::ack);
	EXPECT_TRUE(unit.radio.beacon.empty());  // not connected here
	unit.radio.join(kPhone, unit.radio.bssid(1));
	ask(order, MessageType::ack);
	ASSERT_EQ(unit.radio.beacon.size(), 1U);
	unit.radio.emit(BeaconReports{kPhone, {beacon_element(mac(50), -55, 44)}});
	world.run(300ms);
	auto reports = boss.take(MessageType::beacon_metrics_response);
	ASSERT_EQ(reports.size(), 1U);
	EXPECT_EQ(reports[0].find<tlv::BeaconMetricsResponse>()->reports.size(), 1U);
	ask(order, MessageType::ack);
	EXPECT_TRUE(boss.take(MessageType::beacon_metrics_response).empty());
	world.run(10s);
	reports = boss.take(MessageType::beacon_metrics_response);
	ASSERT_GE(reports.size(), 1U);
	EXPECT_TRUE(reports[0].find<tlv::BeaconMetricsResponse>()->reports.empty());
}

TEST_F(AgentTest, NoBeaconRequestForAStationWithoutMeasurements) {
	tlv::BeaconMetricsQuery query;
	query.station = kPhone;
	query.op_class = 115;
	query.channel = 44;
	const auto order = message(MessageType::beacon_metrics_query).add(query);
	unit.radio.join(kPhone, unit.radio.bssid(1)).supports_beacon = false;
	const auto status = [&] {
		ask(order, MessageType::ack);
		world.run(300ms);
		const auto reports = boss.take(MessageType::beacon_metrics_response);
		return reports.empty() ? -1 : int{reports[0].find<tlv::BeaconMetricsResponse>()->status};
	};
	EXPECT_EQ(status(), 0x80);
	EXPECT_TRUE(unit.radio.beacon.empty());
	// A driver that fails says nothing about the station.
	unit.radio.join(kPhone, unit.radio.bssid(1));
	unit.radio.beacon_works = false;
	EXPECT_EQ(status(), 0xC0);
	EXPECT_EQ(unit.radio.beacon.size(), 1U);
}

TEST_F(AgentTest, NotificationsAreJoinedButNoneIsLost) {
	const auto a = unit.radio.bssid(0), b = unit.radio.bssid(1);
	boss.heard.clear();
	unit.radio.emit(StationJoined{kPhone, a});
	for (int i = 0; i < 10; ++i) {
		unit.radio.emit(StationLeft{kPhone, a, 0});
		unit.radio.emit(StationJoined{kPhone, b});
	}
	unit.radio.emit(StationJoined{kOther, a});
	world.run(500ms);
	EXPECT_EQ(boss.take(MessageType::topology_notification).size(), 2U);  // one for each station
	world.run(5s);
	const auto rest = boss.take(MessageType::topology_notification);
	ASSERT_EQ(rest.size(), 2U);
	EXPECT_FALSE(rest[0].find<tlv::ClientAssociationEvent>()->joined);
	EXPECT_EQ(rest[1].find<tlv::ClientAssociationEvent>()->bssid, b);
	EXPECT_TRUE(rest[1].find<tlv::ClientAssociationEvent>()->joined);
}

TEST_F(AgentTest, LetsGoOfAClientThatIsElsewhere) {
	unit.radio.join(kPhone, unit.radio.bssid(1));
	unit.radio.emit(StationJoined{kPhone, unit.radio.bssid(1)});
	const auto joined = message(MessageType::topology_notification).add(tlv::ClientAssociationEvent{kPhone, mac(50), true});
	boss.al.send_relayed_multicast(joined, world.now);
	world.run(1s);
	EXPECT_TRUE(unit.radio.disconnected.empty());  // it has only just come here
	world.run(3s);
	auto forged = joined;
	forged.tlvs.insert(forged.tlvs.begin(), Tlv{tlv::AlMac::kType, tlv::AlMac{mac(66)}.encode()});
	stranger.al.send_relayed_multicast(forged, world.now);  // from an unknown device
	world.run(1s);
	EXPECT_TRUE(unit.radio.disconnected.empty());
	stranger.al.send_relayed_multicast(joined, world.now);  // from a neighbour, which means nothing
	world.run(1s);
	EXPECT_TRUE(unit.radio.disconnected.empty());
	boss.al.send_relayed_multicast(joined, world.now);
	world.run(1s);
	EXPECT_EQ(unit.radio.disconnected.size(), 1U);
	// Once the controller has named the neighbour, its word counts, until it is taken back.
	const auto members = [](const std::set<MacAddr>& list) {
		auto order = message(MessageType::policy_config_request);
		order.tlvs.push_back(member_list(list));
		return order;
	};
	unit.radio.join(kPhone, unit.radio.bssid(1));
	ask(members({stranger.al_mac}), MessageType::ack, &stranger);
	stranger.al.send_relayed_multicast(joined, world.now);
	world.run(1s);
	EXPECT_EQ(unit.radio.disconnected.size(), 1U);
	ask(members({stranger.al_mac}), MessageType::ack);
	stranger.al.send_relayed_multicast(joined, world.now);
	world.run(1s);
	EXPECT_EQ(unit.radio.disconnected.size(), 2U);
	unit.radio.join(kPhone, unit.radio.bssid(1));
	ask(members({}), MessageType::ack);
	stranger.al.send_relayed_multicast(joined, world.now);
	world.run(1s);
	EXPECT_EQ(unit.radio.disconnected.size(), 2U);
}

TEST_F(AgentTest, UplinkNeedsAPrimaryChannelFromTheController) {
	world.start_controller(boss, kHome, {unit.al_mac}, {}, false);  // only to hand out the settings
	world.run(20s);
	ASSERT_EQ(unit.agent->status().state, AgentState::configured);
	boss.controller.reset();
	const auto topology = [](const Unit& from, std::uint8_t width, std::uint8_t channel) {
		const auto info = Writer{}.mac(mac(50)).u8(0).u8(width).u8(channel).u8(0).take();
		Cmdu cmdu{MessageType::topology_response, 0, {}};
		cmdu.add(tlv::DeviceInformation{from.al_mac, {{mac(50), 0x0108, info}}});
		return cmdu.add(tlv::OperationalBss{{{mac(51), {{mac(50), "Home"}}}}});
	};
	ask(topology(boss, 2, 42), MessageType::ack);  // centre of 80 MHz
	ask(topology(boss, 1, 6), MessageType::ack);   // centre of 40 MHz looks like a channel
	ask(topology(boss, 0, 255), MessageType::ack);
	ask(topology(stranger, 0, 44), MessageType::ack, &stranger);
	EXPECT_TRUE(unit.agent->status().uplinks.empty());
	ask(topology(boss, 0, 44), MessageType::ack);
	const std::map<Band, UplinkTarget> expected{{Band::ghz5, {mac(50), 44}}};
	EXPECT_EQ(unit.agent->status().uplinks, expected);
}

TEST_F(AgentTest, SearchSlowsDown) {
	boss.powered = false;
	stranger.heard.clear();
	world.run(600s);
	const auto count = stranger.take(MessageType::autoconfig_search).size();
	EXPECT_GE(count, 20U);  // two bands each time
	EXPECT_LE(count, 32U);
	EXPECT_EQ(unit.agent->status().state, AgentState::searching);
	EXPECT_FALSE(unit.agent->status().problem.empty());
}

TEST_F(AgentTest, SurvivesAFailingRandomSource) {
	Agent::Options options;
	options.controller = boss.al_mac;
	int calls{0};
	unit.agent = std::make_unique<Agent>(unit.al, unit.radio, options, [&calls](std::span<std::uint8_t>) {
		++calls;
		throw std::runtime_error{"no entropy"};
	});
	Cmdu renew{MessageType::autoconfig_renew, 0, {}};
	boss.al.send(unit.al_mac, renew.add(tlv::SupportedRole{}), world.now);
	world.run(5s);
	EXPECT_GE(calls, 1);
	EXPECT_FALSE(unit.agent->status().problem.empty());
}

}  // namespace

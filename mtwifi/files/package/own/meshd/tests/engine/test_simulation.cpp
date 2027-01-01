// Real agents and a real controller, connected by a simulated network.
#include <gtest/gtest.h>

#include "world.hpp"

using namespace sim;

namespace {

const MacAddr kPhone = mac(200);

struct Home : World {
	explicit Home(bool line, std::uint32_t seed = 1) : World{seed}, main{add()}, first{add()}, second{add()} {
		connect(main, first, true);
		connect(line ? first : main, second);
	}
	void start(std::vector<MacAddr> approved, SteeringSettings steering = {}) {
		start_controller(main, kHome, std::move(approved), steering);
		start_agent(first, main.al_mac);
		start_agent(second, main.al_mac);
	}
	void start_approved(SteeringSettings steering = {}) {
		start({first.al_mac, second.al_mac}, steering);
		run(20s);
	}
	[[nodiscard]] bool has_key(const Unit& unit, const std::string& key) const {
		if (unit.radio.in_force.size() != 2) return false;
		return std::ranges::all_of(unit.radio.in_force, [&key](const auto& entry) { return entry.second.size() == 1 && entry.second[0].key == key; });
	}
	[[nodiscard]] NodeStatus node(const Unit& unit) const {
		const auto nodes = main.controller->nodes(now);
		const auto* found = find(nodes, unit.al_mac);
		return found != nullptr ? *found : NodeStatus{};
	}

	// The phone hears every unit with the given strength and does what it is told.
	void phone_joins(Unit& unit, int dbm) {
		for (auto* old : {&main, &first, &second})
			if (old != &unit && leaves_properly && old->radio.has(kPhone)) {
				const auto at = std::ranges::find(old->radio.clients, kPhone, &StationInfo::mac)->bssid;
				std::erase_if(old->radio.clients, [](const StationInfo& item) { return item.mac == kPhone; });
				old->radio.emit(StationLeft{kPhone, at, 0});
			}
		unit.radio.join(kPhone, unit.radio.bssid(1), dbm);
		unit.radio.emit(StationJoined{kPhone, unit.radio.bssid(1)});
	}
	void obedient_phone(std::map<Unit*, int> strengths) {
		for (auto* unit : {&main, &first, &second}) {
			unit->radio.on_beacon = [this, unit, strengths](const BeaconRequest& request) {
				at(now + 300ms, [unit, strengths, request] {
					std::vector<Bytes> elements;
					for (const auto& [target, dbm] : strengths)
						if (target != unit && target->radio.info[1].channel == request.channel)
							elements.push_back(beacon_element(target->radio.bssid(1), dbm, request.channel));
					unit->radio.emit(BeaconReports{request.station, elements});
				});
			};
			unit->radio.on_btm = [this, unit, strengths](const BtmRequest& request) {
				at(now + 200ms, [unit, request] { unit->radio.emit(BtmResponse{request.station, request.bssid, 0, request.targets.at(0).bssid}); });
				at(now + 900ms, [this, strengths, request] {
					for (const auto& [target, dbm] : strengths)
						if (target->radio.bssid(1) == request.targets.at(0).bssid) phone_joins(*target, dbm);
				});
			};
		}
	}

	Unit& main;
	Unit& first;
	Unit& second;
	bool leaves_properly{true};
};

SteeringSettings steering_on() {
	SteeringSettings settings;
	settings.enabled = true;
	settings.dry_run = false;
	return settings;
}

class Shape : public ::testing::TestWithParam<bool> {};
INSTANTIATE_TEST_SUITE_P(StarAndLine, Shape, ::testing::Bool());

TEST_P(Shape, FirstSetupNeedsApproval) {
	Home home{GetParam()};
	home.start({});
	bool leaked{false};
	home.sniff = [&leaked](const Bytes& payload) {
		const auto type = decode_header(payload)->type;
		if (type == MessageType::autoconfig_renew) return;
		// Only M1 on the way, never the longer answer of the controller with 0x82 in front.
		if (type == MessageType::autoconfig_wsc && payload.at(8) == tlv::RadioId::kType) leaked = true;
	};
	home.start_agent(home.first);
	home.start_agent(home.second);
	std::size_t asked{0};
	const auto watch = home.sniff;
	home.sniff = [&](const Bytes& payload) {
		if (decode_header(payload)->type == MessageType::autoconfig_wsc) ++asked;
	};
	home.main.controller->approve(home.first.al_mac, home.now);  // one side is not enough
	home.run(60s);
	EXPECT_EQ(asked, 0U);
	for (auto* unit : {&home.first, &home.second}) {
		const auto status = unit->agent->status();
		EXPECT_EQ(status.state, AgentState::waiting_for_confirmation);
		EXPECT_FALSE(status.controller);
		EXPECT_EQ(status.controllers, (std::vector<HeardController>{{home.main.al_mac, "main"}}));
		unit->agent->confirm(home.main.al_mac);
	}
	home.main.controller->remove(home.first.al_mac);
	home.sniff = watch;
	home.run(60s);
	EXPECT_FALSE(leaked);
	for (const auto* unit : {&home.first, &home.second}) {
		EXPECT_EQ(unit->agent->status().state, AgentState::waiting_for_approval);
		EXPECT_EQ(unit->agent->status().controller, home.main.al_mac);
		EXPECT_EQ(unit->radio.applies, 0);
		EXPECT_FALSE(home.node(*unit).approved);
		EXPECT_EQ(home.node(*unit).name, "unit " + std::to_string(unit->al_mac.octets[3]));
		home.main.controller->approve(unit->al_mac, home.now);
	}
	home.run(6s);
	for (const auto* unit : {&home.first, &home.second}) {
		EXPECT_EQ(unit->agent->status().state, AgentState::configured);
		EXPECT_EQ(unit->radio.applies, 1);
		EXPECT_TRUE(home.has_key(*unit, "first password"));
		// Our own access points do not offer the backhaul; the uplink gets to know it.
		EXPECT_FALSE(unit->radio.in_force.begin()->second[0].backhaul);
		EXPECT_EQ(unit->handovers, 1);
		EXPECT_EQ(unit->handed_over, kHome);
		const std::map<Band, UplinkTarget> expected{{Band::ghz2, {home.main.radio.bssid(0), 6}}, {Band::ghz5, {home.main.radio.bssid(1), 36}}};
		EXPECT_EQ(unit->agent->status().uplinks, expected);
		EXPECT_TRUE(home.node(*unit).configured);
	}
	home.run(1h);
	EXPECT_EQ(home.first.radio.applies + home.second.radio.applies, 2);

	const auto nodes = home.main.controller->nodes(home.now);
	ASSERT_EQ(nodes.size(), 3U);
	EXPECT_EQ(nodes[0].al_mac, home.main.al_mac);
	EXPECT_FALSE(nodes[0].uplink);
	EXPECT_TRUE(nodes[0].approved && nodes[0].online && nodes[0].configured);
	EXPECT_EQ(nodes[0].networks.size(), 2U);
	EXPECT_EQ(home.node(home.first).uplink, home.main.al_mac);
	EXPECT_TRUE(home.node(home.first).wireless_uplink);
	EXPECT_EQ(home.node(home.second).uplink, GetParam() ? home.first.al_mac : home.main.al_mac);
	EXPECT_FALSE(home.node(home.second).wireless_uplink);
	EXPECT_EQ(home.node(home.second).radios.at(1).channel, 36);
	EXPECT_EQ(home.node(home.second).radios.at(1).band, Band::ghz5);
	EXPECT_EQ(home.node(home.second).radios.at(1).utilization, 40);
	EXPECT_EQ(home.main.radio.applies, 0);
}

TEST_P(Shape, NewKeyReachesEverybodyOnce) {
	Home home{GetParam()};
	home.start_approved();
	home.main.controller->set_networks(kHome, home.now);
	home.run(60s);
	EXPECT_EQ(home.first.radio.applies, 1);
	home.main.controller->set_networks({bss("Home", "second password", true, true)}, home.now);
	home.run(10s);
	for (const auto* unit : {&home.first, &home.second}) {
		EXPECT_TRUE(home.has_key(*unit, "second password"));
		EXPECT_EQ(unit->radio.applies, 2);
		EXPECT_EQ(unit->handovers, 2);
	}
	home.run(10min);
	EXPECT_EQ(home.first.radio.applies + home.second.radio.applies, 4);
}

TEST(Simulation, SecondNewKeyRightAfterTheFirst) {
	Home home{false};
	home.start_approved();
	home.main.controller->set_networks({bss("Home", "second password")}, home.now);
	home.run(100ms);
	home.main.controller->set_networks({bss("Home", "third password")}, home.now);
	home.run(30s);
	EXPECT_TRUE(home.has_key(home.first, "third password"));
	EXPECT_TRUE(home.has_key(home.second, "third password"));
}

TEST(Simulation, BackhaulOnlyNetworkStaysOffTheAgents) {
	Home home{false};
	const std::vector<BssConfig> networks{bss("Home", "home password"), bss("Link", "link password", false, true)};
	home.start_controller(home.main, networks, {home.first.al_mac});
	home.start_agent(home.first, home.main.al_mac);
	home.run(20s);
	EXPECT_EQ(home.first.radio.in_force.begin()->second, std::vector{networks[0]});
	EXPECT_EQ(home.first.handed_over, networks);
	EXPECT_EQ(home.first.agent->status().uplinks.at(Band::ghz5).bssid, home.main.radio.bssid(1, 1));
	// Only the key for the uplink changes: no restart of the Wi-Fi.
	home.main.controller->set_networks({networks[0], bss("Link", "other password", false, true)}, home.now);
	home.run(20s);
	EXPECT_EQ(home.first.radio.applies, 1);
	EXPECT_EQ(home.first.handovers, 2);
	EXPECT_EQ(home.first.handed_over.at(1).key, "other password");
}

TEST_P(Shape, UplinksFollowTheChannelOfTheController) {
	Home home{GetParam()};
	home.main.radio.info[1].channel = 0;  // not known yet
	home.start_approved();
	const auto uplinks = [](const Unit& unit) { return unit.agent->status().uplinks; };
	for (const auto* unit : {&home.first, &home.second}) {
		EXPECT_FALSE(uplinks(*unit).contains(Band::ghz5));
		EXPECT_EQ(uplinks(*unit).at(Band::ghz2).channel, 6);
	}
	for (const auto channel : Bytes{44, 149, 100}) {
		home.main.radio.set_channel(home.main.radio.info[1].ruid, channel);
		home.run(2s);
		const UplinkTarget expected{home.main.radio.bssid(1), channel};
		for (const auto* unit : {&home.first, &home.second}) EXPECT_EQ(uplinks(*unit).at(Band::ghz5), expected);
		EXPECT_EQ(home.node(home.main).radios.at(1).channel, channel);
	}
	// Unknown for a moment: the last one stays.
	home.main.radio.set_channel(home.main.radio.info[1].ruid, 0);
	home.run(70s);
	EXPECT_EQ(uplinks(home.first).at(Band::ghz5).channel, 100);
	// The channel of another agent is of no interest here.
	home.second.radio.set_channel(home.second.radio.info[1].ruid, 48);
	home.main.radio.set_channel(home.main.radio.info[1].ruid, 36);
	home.run(2s);
	EXPECT_EQ(uplinks(home.first).at(Band::ghz5).channel, 36);
	// One that starts later learns it as well.
	home.start_agent(home.second, home.main.al_mac);
	EXPECT_TRUE(uplinks(home.second).empty());
	home.run(10s);
	EXPECT_EQ(uplinks(home.second).at(Band::ghz5).channel, 36);
	EXPECT_EQ(home.first.radio.applies, 1);
}

TEST_P(Shape, ControllerGoesAwayAndComesBack) {
	Home home{GetParam()};
	home.start_approved();
	home.main.powered = false;
	home.run(10min);
	for (const auto* unit : {&home.first, &home.second}) {
		const auto status = unit->agent->status();
		EXPECT_FALSE(status.controller_reachable);
		EXPECT_EQ(status.state, AgentState::searching);
		EXPECT_FALSE(status.problem.empty());
		EXPECT_EQ(status.uplinks.size(), 2U);
		EXPECT_TRUE(home.has_key(*unit, "first password"));
	}
	EXPECT_FALSE(home.node(home.first).online && home.main.powered);
	home.main.powered = true;
	home.start_controller(home.main, kHome, {home.first.al_mac, home.second.al_mac});  // restarted, knows nothing
	EXPECT_EQ(home.node(home.first).last_seen_seconds, -1);
	home.run(70s);
	for (const auto* unit : {&home.first, &home.second}) {
		EXPECT_EQ(unit->agent->status().state, AgentState::configured);
		EXPECT_TRUE(unit->agent->status().problem.empty());
		EXPECT_TRUE(home.node(*unit).configured && home.node(*unit).online);
		EXPECT_EQ(unit->radio.applies, 1);
	}
}

TEST(Simulation, NodeGoesOffline) {
	Home home{false};
	home.start_approved();
	home.phone_joins(home.second, -50);
	home.run(3s);
	EXPECT_EQ(home.node(home.second).clients.size(), 1U);
	home.second.powered = false;
	home.run(185s);
	EXPECT_FALSE(home.node(home.second).online);
	EXPECT_FALSE(home.node(home.second).uplink);
	EXPECT_TRUE(home.node(home.second).clients.empty());
	EXPECT_TRUE(home.node(home.first).online);
}

TEST(Simulation, FailedApplyIsTriedAgain) {
	Home home{false};
	home.first.radio.apply_works = false;
	home.start_approved();
	EXPECT_NE(home.first.agent->status().state, AgentState::configured);
	EXPECT_FALSE(home.first.agent->status().problem.empty());
	home.first.radio.apply_works = true;
	home.run(70s);
	EXPECT_EQ(home.first.agent->status().state, AgentState::configured);
	EXPECT_TRUE(home.first.agent->status().problem.empty());
}

TEST(Simulation, SettingsCountOnlyWhenTheDriverSaysSo) {
	Home home{false};
	auto& unit = home.first;
	unit.radio.later = [&home](std::function<void()> action) { home.at(home.now + 20s, std::move(action)); };
	unit.radio.restart_works = false;
	home.start({unit.al_mac});
	home.run(10s);
	EXPECT_EQ(unit.radio.applies, 1);
	EXPECT_EQ(unit.agent->status().state, AgentState::waiting_for_settings);
	home.main.controller->set_networks({bss("Home", "second password", true, true)}, home.now);
	home.run(8s);
	EXPECT_EQ(unit.radio.applies, 1);  // not while the first is under way
	home.run(5min);
	EXPECT_EQ(unit.agent->status().state, AgentState::waiting_for_settings);
	EXPECT_FALSE(unit.agent->status().problem.empty());
	EXPECT_EQ(unit.handovers, 0);
	EXPECT_GE(unit.radio.applies, 4);
	EXPECT_LE(unit.radio.applies, 7);  // less and less often
	unit.radio.restart_works = true;
	home.run(90s);
	EXPECT_EQ(unit.agent->status().state, AgentState::configured);
	EXPECT_TRUE(unit.agent->status().problem.empty());
	EXPECT_TRUE(home.has_key(unit, "second password"));
	EXPECT_EQ(unit.handovers, 1);
	const auto applies = unit.radio.applies;
	home.run(1h);
	EXPECT_EQ(unit.radio.applies, applies);
	// And one that never reports anything does not block for ever.
	unit.radio.later = [](const std::function<void()>&) {};
	home.main.controller->set_networks({bss("Home", "third password", true, true)}, home.now);
	home.run(10s);
	unit.radio.later = nullptr;
	home.run(200s);
	EXPECT_TRUE(home.has_key(unit, "third password"));
}

TEST(Simulation, RadioThatAppearsLaterGetsItsSettings) {
	Home home{false};
	const auto ruid = std::exchange(home.first.radio.info[1].ruid, MacAddr{});
	home.start_approved();
	EXPECT_EQ(home.first.agent->status().state, AgentState::configured);
	EXPECT_EQ(home.first.radio.in_force.size(), 1U);
	home.run(10min);
	EXPECT_EQ(home.first.radio.applies, 1);
	home.first.radio.info[1].ruid = ruid;
	home.run(10s);
	EXPECT_TRUE(home.has_key(home.first, "first password"));
	EXPECT_EQ(home.first.radio.applies, 2);
	EXPECT_TRUE(home.node(home.first).configured);
	// Away for a moment, as while the Wi-Fi restarts.
	home.first.radio.info[1].ruid = {};
	home.run(5s);
	home.first.radio.info[1].ruid = ruid;
	home.run(60s);
	EXPECT_EQ(home.first.radio.applies, 2);
}

TEST(Simulation, AddressChangesWhileSettingsAreApplied) {
	Home home{false};
	auto& unit = home.first;
	unit.radio.later = [&home](std::function<void()> action) { home.at(home.now + 110s, std::move(action)); };
	unit.radio.changes_address = true;
	home.start({unit.al_mac, home.second.al_mac});
	const auto old = unit.radio.info[1].ruid;
	home.run(8min);
	ASSERT_NE(unit.radio.info[1].ruid, old);
	EXPECT_EQ(unit.agent->status().state, AgentState::configured);
	EXPECT_EQ(unit.radio.applies, 2);  // the second for the new name, and then no more
	const auto settled = [&] {
		const auto node = home.node(unit);
		EXPECT_TRUE(node.configured);
		EXPECT_EQ(node.radios.size(), 2U);
		for (const auto& radio : node.radios) {
			EXPECT_TRUE(radio.ruid == unit.radio.info[0].ruid || radio.ruid == unit.radio.info[1].ruid);
			EXPECT_NE(radio.channel, 0);
		}
	};
	settled();
	std::size_t messages{0};
	const auto count = [&messages](const Bytes& payload) {
		const auto type = decode_header(payload)->type;
		if (type == MessageType::autoconfig_renew || type == MessageType::autoconfig_wsc) ++messages;
	};
	home.sniff = count;
	home.run(2h);
	EXPECT_EQ(messages, 0U);
	EXPECT_EQ(unit.radio.applies, 2);
	// The old name must not bring back the old key.
	home.sniff = nullptr;
	home.main.controller->set_networks({bss("Home", "second password", true, true)}, home.now);
	home.run(5min);
	EXPECT_TRUE(home.has_key(unit, "second password"));
	EXPECT_EQ(unit.handed_over, (std::vector<BssConfig>{bss("Home", "second password", true, true)}));
	settled();
	home.sniff = count;
	home.run(1h);
	EXPECT_EQ(messages, 0U);
}

TEST(Simulation, NewAddressOfTheControllerReachesTheUplinks) {
	Home home{false};
	home.start_approved();
	for (const bool event : {true, false}) {
		home.main.radio.change_address(1);
		if (event) home.main.radio.emit(NetworksChanged{});
		home.run(10s);
		for (const auto* unit : {&home.first, &home.second}) EXPECT_EQ(unit->agent->status().uplinks.at(Band::ghz5).bssid, home.main.radio.bssid(1)) << event;
		EXPECT_EQ(home.node(home.main).radios.size(), 2U);
	}
	EXPECT_EQ(home.first.radio.applies, 1);
}

TEST(Simulation, SteersToTheNewAddress) {
	Home home{false};
	home.start_approved(steering_on());
	home.main.radio.change_address(1);
	home.first.radio.change_address(1);
	home.run(30s);
	home.obedient_phone({{&home.main, -50}, {&home.first, -80}});
	home.phone_joins(home.first, -80);
	home.run(3min);
	ASSERT_FALSE(home.first.radio.btm.empty());
	EXPECT_EQ(home.first.radio.btm.back().targets.at(0).bssid, home.main.radio.bssid(1));
	EXPECT_EQ(home.first.radio.btm.back().bssid, home.first.radio.bssid(1));
	EXPECT_TRUE(home.main.radio.has(kPhone));
}

TEST(Simulation, SwitchedOffBandDoesNotCount) {
	Home home{false};
	home.start_approved();
	auto& radio = home.first.radio;
	const auto slow = radio.info[0];
	radio.info.erase(radio.info.begin());
	std::erase_if(radio.bss, [&slow](const BssInfo& item) { return item.ruid == slow.ruid; });
	home.main.controller->set_networks({bss("Home", "second password", true, true)}, home.now);
	home.run(75s);
	EXPECT_EQ(home.node(home.first).radios.size(), 1U);
	EXPECT_TRUE(home.node(home.first).configured);
	std::size_t renews{0};
	home.sniff = [&renews](const Bytes& payload) { renews += decode_header(payload)->type == MessageType::autoconfig_renew ? 1 : 0; };
	home.run(1h);
	EXPECT_EQ(renews, 0U);
}

TEST(Simulation, ConfirmingAnotherController) {
	Home home{false};
	home.start_approved();
	auto& other = home.add();
	home.connect(home.first, other);
	home.start_controller(other, {bss("Other", "other password")}, {home.first.al_mac});
	home.run(70s);
	EXPECT_EQ(home.first.agent->status().controllers.size(), 2U);
	EXPECT_EQ(home.first.agent->status().controller, home.main.al_mac);
	home.first.agent->confirm(other.al_mac);
	home.run(10s);
	EXPECT_EQ(home.first.agent->status().controller, other.al_mac);
	EXPECT_TRUE(home.has_key(home.first, "other password"));
}

TEST(Simulation, SecondControllerIsIgnored) {
	Home home{false};
	home.start_approved();
	auto& intruder = home.add();
	home.connect(home.first, intruder);
	home.start_controller(intruder, {bss("Evil", "evil password")}, {home.first.al_mac, home.second.al_mac});
	home.run(5min);
	intruder.controller->set_networks({bss("Evil", "other password")}, home.now);
	home.run(5min);
	for (const auto* unit : {&home.first, &home.second}) {
		EXPECT_EQ(unit->agent->status().controller, home.main.al_mac);
		EXPECT_EQ(unit->radio.applies, 1);
		EXPECT_TRUE(home.has_key(*unit, "first password"));
	}
	// Bound from before a restart: also while its own controller is away.
	home.main.powered = false;
	home.start_agent(home.first, home.main.al_mac);
	home.run(5min);
	EXPECT_EQ(home.first.radio.applies, 1);
}

TEST(Simulation, ConvergesWithLostDelayedAndReorderedFrames) {
	for (std::uint32_t seed = 1; seed <= 12; ++seed) {
		SCOPED_TRACE(seed);
		Home home{seed % 2 == 0, seed};
		home.loss = 0.2;
		home.jitter = 300ms;
		home.start({home.first.al_mac, home.second.al_mac});
		home.run(5min);
		EXPECT_TRUE(home.has_key(home.first, "first password"));
		EXPECT_TRUE(home.has_key(home.second, "first password"));
		home.main.controller->set_networks({bss("Home", "second password", true, true)}, home.now);
		home.run(5min);
		for (const auto* unit : {&home.first, &home.second}) {
			EXPECT_TRUE(home.has_key(*unit, "second password"));
			EXPECT_EQ(unit->agent->status().uplinks.size(), 2U);
			EXPECT_LE(unit->radio.applies, 4);  // two, or one more each time when a radio had to wait
			EXPECT_TRUE(home.node(*unit).online && home.node(*unit).configured);
		}
		const auto applies = home.first.radio.applies + home.second.radio.applies;
		home.run(30min);
		EXPECT_EQ(home.first.radio.applies + home.second.radio.applies, applies);
	}
}

TEST(Simulation, HostileSenderChangesNothing) {
	Home home{false};
	home.start_approved();
	home.phone_joins(home.first, -50);
	home.run(5s);
	auto& attacker = home.add();
	home.connect(home.first, attacker);
	home.run(70s);  // by now the controller unit lists it as a neighbour
	const auto random = home.random();
	std::size_t orders{0};
	for (int round = 0; round < 300; ++round) {
		const auto low = static_cast<std::uint8_t>(round);
		for (const auto* victim : {&home.main, &home.first}) {
			// Settings nobody asked for, valid for some other M1.
			wsc::Enrollee enrollee{victim->al_mac, Band::ghz5, false, device("x"), random};
			if (round < 10) {
				const auto forged = wsc::build_m2(enrollee.m1(), {bss("Evil", "evil password")}, device("evil"), random);
				Cmdu m2{MessageType::autoconfig_wsc, 0, {}};
				attacker.al.send(victim->al_mac, m2.add(tlv::RadioId{victim->radio.info[1].ruid}).add(tlv::Wsc{forged->at(0)}), home.now);
			}
			const auto bssid = victim->radio.bssid(1);
			tlv::SteeringRequest steer;
			steer.bssid = bssid;
			steer.stations = {kPhone};
			steer.targets = {{mac(250), 115, 36}};
			attacker.al.send(victim->al_mac, Cmdu{MessageType::client_steering_request, 0, {}}.add(steer), home.now);
			attacker.al.send(victim->al_mac, Cmdu{MessageType::client_association_control, 0, {}}.add(tlv::AssociationControl{bssid, false, 60, {kPhone}}),
			                 home.now);
			attacker.al.send(victim->al_mac,
			                 Cmdu{MessageType::channel_selection_request, 0, {}}.add(tlv::ChannelPreference{victim->radio.info[1].ruid, {{115, {48}, 14, 0}}}),
			                 home.now);
			attacker.al.send(victim->al_mac, Cmdu{MessageType::policy_config_request, 0, {}}.add(tlv::MetricReportingPolicy{1, {}}), home.now);
			attacker.al.send(victim->al_mac, Cmdu{MessageType::autoconfig_renew, 0, {}}.add(tlv::SupportedRole{}), home.now);
			// Reports about clients and topology from a device that was never approved.
			attacker.al.send(victim->al_mac, Cmdu{MessageType::topology_response, 0, {}}.add(tlv::DeviceInformation{attacker.al_mac, {}}), home.now);
			orders += 5;
			Bytes garbage(static_cast<std::size_t>(home.dice() % 200), 0);
			random(garbage);
			attacker.send("p0", kMulticast1905, kEtherType1905, garbage);
			Cmdu nonsense{static_cast<MessageType>(home.dice() % 2 == 0 ? 0x8000 + home.dice() % 0x20 : home.dice() % 0x10), 0, {}};
			for (int i = 0; i < 4; ++i) {
				Bytes value(static_cast<std::size_t>(home.dice() % 40), 0);
				random(value);
				// Not the AL MAC: pretending to be somebody else is possible in 1905.
				nonsense.tlvs.push_back({static_cast<std::uint8_t>(2 + home.dice() % 0xB0), value});
			}
			attacker.al.send(victim->al_mac, nonsense, home.now);
		}
		// Clients that are said to be somewhere else now.
		if (round % 10 == 0)
			attacker.al.send_relayed_multicast(Cmdu{MessageType::topology_notification, 0, {}}.add(tlv::ClientAssociationEvent{kPhone, mac(250), true}),
			                                   home.now);
		// Devices that do not exist.
		Cmdu search{MessageType::autoconfig_search, 0, {}};
		search.add(tlv::AlMac{mac(230, low, static_cast<std::uint8_t>(round >> 8U))}).add(tlv::SearchedRole{}).add(tlv::SearchedBand{});
		attacker.al.send_relayed_multicast(search, home.now);
		home.run(100ms);
	}
	EXPECT_EQ(orders, 3000U);
	home.run(5s);
	for (const auto* unit : {&home.main, &home.first, &home.second}) {
		EXPECT_TRUE(unit->radio.btm.empty());
		EXPECT_TRUE(unit->radio.blocked.empty());
		EXPECT_TRUE(unit->radio.channels.empty());
		EXPECT_TRUE(unit->radio.disconnected.empty());
	}
	EXPECT_EQ(home.main.radio.applies, 0);
	EXPECT_EQ(home.first.radio.applies, 1);
	EXPECT_EQ(home.second.radio.applies, 1);
	const auto nodes = home.main.controller->nodes(home.now);
	EXPECT_EQ(nodes.size(), 3U + 16U);
	EXPECT_EQ(std::ranges::count(nodes, true, &NodeStatus::approved), 3);
	EXPECT_TRUE(home.node(home.first).online && home.node(home.first).configured);
	EXPECT_EQ(home.node(home.first).clients.size(), 1U);
	EXPECT_EQ(home.first.agent->status().state, AgentState::configured);
	// And it still works.
	home.main.controller->set_networks({bss("Home", "second password", true, true)}, home.now);
	home.run(60s);
	EXPECT_TRUE(home.has_key(home.first, "second password"));
}

TEST(Simulation, SteersFromAgentToAgentAndToTheController) {
	for (const bool to_main : {false, true}) {
		Home home{false};
		home.main.radio.info[1].channel = 149;
		home.start_approved(steering_on());
		auto& target = to_main ? home.main : home.second;
		home.obedient_phone({{&target, -50}});
		if (to_main) home.second.radio.info[1].channel = 48;
		home.phone_joins(home.first, -82);
		home.run(3min);
		EXPECT_FALSE(home.first.radio.has(kPhone));
		EXPECT_TRUE(target.radio.has(kPhone));
		EXPECT_EQ(home.first.radio.btm.size(), 1U);
		const auto log = home.main.controller->steering_log(home.now);
		ASSERT_EQ(log.size(), 1U);
		EXPECT_EQ(log[0].result, "成功");
		EXPECT_EQ(log[0].to, target.radio.bssid(1));
		EXPECT_EQ(home.node(target).clients.at(0).signal_dbm, -50);
	}
}

TEST(Simulation, SteersAwayFromTheController) {
	Home home{false};
	home.start_approved(steering_on());
	home.obedient_phone({{&home.first, -50}});
	home.phone_joins(home.main, -82);
	home.run(2min);
	EXPECT_TRUE(home.first.radio.has(kPhone));
	EXPECT_EQ(home.main.radio.btm.size(), 1U);
}

TEST(Simulation, PhoneThatCannotMeasureIsAskedOnce) {
	Home home{false};
	home.start_approved();
	home.main.controller->set_steering(steering_on());
	home.obedient_phone({{&home.second, -50}});
	home.phone_joins(home.first, -82);
	home.first.radio.clients.back().supports_beacon = false;
	home.run(10min);
	EXPECT_TRUE(home.first.radio.beacon.empty());
	EXPECT_TRUE(home.first.radio.btm.empty());
	EXPECT_TRUE(home.first.radio.has(kPhone));
}

TEST(Simulation, SteeringOffDoesNotEvenAsk) {
	Home home{false};
	home.start_approved();
	home.obedient_phone({{&home.second, -50}});
	home.phone_joins(home.first, -82);
	home.run(10min);
	EXPECT_TRUE(home.first.radio.beacon.empty());
	SteeringSettings settings;
	settings.enabled = true;  // dry_run stays on
	home.main.controller->set_steering(settings);
	home.run(3min);
	EXPECT_FALSE(home.first.radio.beacon.empty());
	EXPECT_TRUE(home.first.radio.btm.empty());
	EXPECT_EQ(home.main.controller->steering_log(home.now).size(), 1U);
}

TEST_P(Shape, RoamingClientLeavesNoGhost) {
	Home home{GetParam()};
	home.start_approved();
	home.run(70s);
	home.leaves_properly = false;  // the old access point does not notice
	Unit* const way[]{&home.first, &home.second, &home.main, &home.second, &home.first};
	for (auto* unit : way) {
		home.phone_joins(*unit, -50);
		home.run(5s);
		for (const auto* other : {&home.main, &home.first, &home.second}) {
			EXPECT_EQ(other->radio.has(kPhone), other == unit);
			EXPECT_EQ(home.node(*other).clients.size(), other == unit ? 1U : 0U);
		}
	}
}

TEST(Simulation, EitherHalfOfTheControllerUnitMayGoFirst) {
	Home home{false};
	home.start_approved();
	home.main.controller.reset();
	home.run(1s);
	home.main.agent.reset();
	home.start_controller(home.main, kHome, {home.first.al_mac});
	home.run(1s);
	EXPECT_EQ(home.main.controller->nodes(home.now).at(0).al_mac, home.main.al_mac);
	home.main.agent.reset();
	home.run(1s);
	EXPECT_EQ(home.node(home.main).al_mac, MacAddr{});
}

TEST(Simulation, RemovedDeviceGetsNothingMore) {
	Home home{false};
	home.start_approved();
	home.main.controller->remove(home.first.al_mac);
	home.main.controller->remove(home.main.al_mac);
	home.main.controller->set_networks({bss("Home", "second password")}, home.now);
	home.run(3min);
	EXPECT_TRUE(home.has_key(home.first, "first password"));
	EXPECT_TRUE(home.has_key(home.second, "second password"));
	EXPECT_FALSE(home.node(home.first).approved);
	EXPECT_TRUE(home.node(home.main).approved);
}

}  // namespace

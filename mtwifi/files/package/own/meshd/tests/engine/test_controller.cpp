#include <gtest/gtest.h>

#include "world.hpp"

using namespace sim;

namespace {

// Agents written by hand, to say things a real one does not.
class ControllerTest : public ::testing::Test {
protected:
	void start(std::vector<BssConfig> networks = kHome) {
		world.connect(main, unit);
		world.connect(main, other);
		world.start_controller(main, networks, {unit.al_mac, other.al_mac}, {}, false);
		world.run(1s);
	}
	void send(Unit& from, Cmdu cmdu) {
		from.al.send(main.al_mac, std::move(cmdu), world.now);
		world.run(300ms);
	}
	std::vector<Cmdu> setup(Unit& from, std::uint8_t max_bss, bool wpa3 = false) {
		from.heard.clear();
		wsc::Enrollee enrollee{from.al_mac, Band::ghz5, wpa3, device("\x01<name>\n"), world.random()};
		Cmdu m1{MessageType::autoconfig_wsc, 0, {}};
		m1.add(tlv::RadioBasicCapabilities{mac(70), max_bss, {}}).add(tlv::Wsc{enrollee.m1()});
		send(from, m1);
		opened.clear();
		auto answers = from.take(MessageType::autoconfig_wsc);
		for (const auto& answer : answers)
			for (const auto& m2 : answer.all<tlv::Wsc>()) opened.push_back(enrollee.open_m2(m2.message).value());
		return answers;
	}
	Cmdu topology(Unit& from, const std::vector<MacAddr>& neighbors, const std::vector<tlv::AssociatedClients::Client>& clients = {}) {
		Cmdu cmdu{MessageType::topology_response, 0, {}};
		cmdu.add(tlv::DeviceInformation{from.al_mac, {{from.list[0].mac, 0x0001, {}}}});
		tlv::Neighbors1905 list{from.list[0].mac, {}};
		for (const auto& neighbor : neighbors) list.neighbors.push_back({neighbor, false});
		const auto bssid = mac(from.al_mac.octets[3], 1, 1);
		cmdu.add(list).add(tlv::OperationalBss{{{mac(70), {{bssid, "Home"}}}}}).add(tlv::AssociatedClients{{{bssid, clients}}});
		return cmdu;
	}
	NodeStatus node(const Unit& which) { return *find(main.controller->nodes(world.now), which.al_mac); }

	World world;
	Unit& main{world.add()};
	Unit& unit{world.add()};
	Unit& other{world.add()};
	std::vector<wsc::Enrollee::Settings> opened;
};

TEST_F(ControllerTest, FitsTheNetworksIn) {
	start({bss("Back", "backhaul key", false, true), bss("Home", "home password"), bss("Kids", "kids password")});
	ASSERT_EQ(setup(unit, 2).size(), 1U);
	ASSERT_EQ(opened.size(), 2U);
	EXPECT_EQ(opened[0].bss.ssid, "Home");
	EXPECT_EQ(opened[1].bss.ssid, "Kids");
	EXPECT_NE(node(unit).note.find("無線回程"), std::string::npos);
	setup(unit, 4);
	EXPECT_EQ(opened.size(), 3U);
	EXPECT_TRUE(node(unit).note.empty());
	EXPECT_TRUE(node(unit).configured);
	EXPECT_EQ(node(unit).name, "name");
}

TEST_F(ControllerTest, TellsAboutWpa3AndBadSettings) {
	auto networks = kHome;
	networks[0].security = Security::wpa2_wpa3;
	start(networks);
	setup(unit, 4, false);
	EXPECT_EQ(opened.at(0).bss.security, Security::wpa2);
	EXPECT_NE(node(unit).note.find("WPA3"), std::string::npos);
	setup(unit, 4, true);
	EXPECT_EQ(opened.at(0).bss.security, Security::wpa2_wpa3);
	EXPECT_TRUE(node(unit).note.empty());
	main.controller->set_networks({bss("Home", "short")}, world.now);
	EXPECT_TRUE(setup(unit, 4).empty());
	EXPECT_FALSE(node(unit).note.empty());
	EXPECT_FALSE(node(unit).configured);
}

TEST_F(ControllerTest, UplinkNetworkIsNeverWeakened) {
	auto link = bss("mesh-abc", "uplink password", false, true);
	link.security = Security::wpa3;
	auto home = kHome[0];
	home.security = Security::wpa2_wpa3;
	start({home, link});
	setup(unit, 4, false);
	ASSERT_EQ(opened.size(), 2U);
	EXPECT_EQ(opened[0].bss.security, Security::wpa2);
	EXPECT_EQ(opened[1].bss.security, Security::wpa3);
}

TEST_F(ControllerTest, RadioWithoutSettingsIsNotConfigured) {
	start();
	setup(unit, 4);
	EXPECT_TRUE(node(unit).configured);
	auto report = topology(unit, {});
	std::erase_if(report.tlvs, [](const Tlv& tlv) { return tlv.type == tlv::OperationalBss::kType; });
	send(unit, report.add(tlv::OperationalBss{{{mac(70), {}}, {mac(71), {}}}}));
	EXPECT_FALSE(node(unit).configured);
	EXPECT_FALSE(node(unit).note.empty());
	unit.heard.clear();
	world.run(6s);
	EXPECT_FALSE(unit.take(MessageType::autoconfig_renew).empty());
}

TEST_F(ControllerTest, NeverOrdersATeardownBecauseNothingIsSet) {
	start({});
	EXPECT_TRUE(setup(unit, 4).empty());
	EXPECT_FALSE(node(unit).note.empty());
}

TEST_F(ControllerTest, ReportedLoopsDoNotHang) {
	start();
	send(unit, topology(unit, {other.al_mac, main.al_mac, mac(88), unit.al_mac}));
	send(other, topology(other, {unit.al_mac, main.al_mac, other.al_mac}));
	EXPECT_EQ(node(unit).uplink, main.al_mac);
	EXPECT_EQ(node(other).uplink, main.al_mac);
}

TEST_F(ControllerTest, TheLaterAssociationWins) {
	start();
	const auto phone = mac(200);
	send(unit, topology(unit, {}, {{phone, 100}}));
	EXPECT_EQ(node(unit).clients.size(), 1U);
	send(other, topology(other, {}, {{phone, 20}}));
	EXPECT_EQ(node(unit).clients.size(), 0U);
	EXPECT_EQ(node(other).clients.size(), 1U);
	send(unit, topology(unit, {}, {{phone, 101}}));  // has not noticed yet
	EXPECT_EQ(node(unit).clients.size(), 0U);
	EXPECT_EQ(node(other).clients.size(), 1U);
}

TEST_F(ControllerTest, EverythingReportedIsLimited) {
	start();
	Cmdu huge{MessageType::topology_response, 0, {}};
	tlv::DeviceInformation information{unit.al_mac, {}};
	tlv::OperationalBss operational;
	tlv::AssociatedClients clients;
	for (std::uint8_t i = 0; i < 200; ++i) {
		information.interfaces.push_back({mac(100, i), 0x0001, {}});
		operational.radios.push_back({mac(101, i), {{mac(102, i), std::string(32, '\xFF')}, {mac(103, i), "x"}}});
		tlv::AssociatedClients::Bss bss_clients{mac(102, i), {}};
		for (std::uint8_t c = 0; c < 20; ++c) bss_clients.clients.push_back({mac(104, i, c), 1});
		clients.bss.push_back(bss_clients);
	}
	send(unit, huge.add(information).add(operational).add(clients));
	const auto status = node(unit);
	EXPECT_EQ(status.radios.size(), 4U);
	EXPECT_LE(status.networks.size(), 16U);
	EXPECT_EQ(status.clients.size(), 256U);
}

TEST_F(ControllerTest, AnswersTopologyWithoutAnAgent) {
	start();
	unit.heard.clear();
	send(unit, {MessageType::topology_query, 0, {}});
	const auto answers = unit.take(MessageType::topology_response);
	ASSERT_EQ(answers.size(), 1U);
	EXPECT_TRUE(answers[0].find<tlv::SupportedService>()->controller);
	EXPECT_EQ(answers[0].all<tlv::Neighbors1905>().at(0).neighbors.size(), 2U);
}

}  // namespace

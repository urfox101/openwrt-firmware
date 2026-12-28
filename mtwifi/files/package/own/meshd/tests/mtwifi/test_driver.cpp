#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <random>

#include "driver.hpp"
#include "fake_system.hpp"
#include "netlink_builder.hpp"
#include "uplink.hpp"

namespace mesh::mtwifi {
namespace {

using namespace std::chrono_literals;
using namespace mesh::test;

const BssConfig kHome{"Home", Security::wpa2, "password1", true, false};
const BssConfig kBackhaul{"mesh-back", Security::wpa2, "backhaulkey", false, true};
constexpr const char* kMarker{"/var/run/meshd-uci/restart-needed"};
constexpr const char* kBackup{"/etc/meshd/previous-wireless"};

std::string logged;

class MtWifi : public testing::Test {
protected:
	MtWifi() {
		logged.clear();
		set_log_sink([](LogLevel, const std::string& text) { logged += text + "\n"; });
	}
	~MtWifi() override {
		set_log_sink(nullptr);
		// No test may ever get a key into the log or onto a command line.
		for (const auto* secret : {"password1", "backhaulkey", "guestguest", "elsewhere1"}) {
			EXPECT_EQ(logged.find(secret), std::string::npos);
			for (const auto& command : seen_) EXPECT_EQ(command.find(secret), std::string::npos);
		}
		for (const auto& write : seen_writes_) {
			if ((write.oid & 0x7FFFU) != 0x0647) continue;
			EXPECT_EQ(write.data.size(), 420U);
			EXPECT_TRUE(write.data[0] == 7 || write.data[0] == 12 || write.data[0] == 13);
		}
		for (const auto& set : seen_sets_) EXPECT_EQ(set.find("map"), std::string::npos);
	}
	void TearDown() override {
		seen_ = system->commands;
		seen_writes_ = system->writes;
		seen_sets_ = system->sets;
		driver.reset();
	}

	void start() {
		driver = make_driver({}, std::move(owned_));
		driver->radio().on_event([this](const RadioEvent& event) { events.push_back(event); });
	}
	void run(std::chrono::milliseconds duration) {
		for (const auto end = now + duration; now < end; now += 200ms) {
			driver->tick(now);
			if (system->replacing > 0) --system->replacing;
		}
	}
	MacAddr ruid(const char* interface) { return system->interfaces[interface].mac; }
	void send(const Bytes& message) {
		system->messages.push_back(message);
		driver->dispatch(now);
	}
	template <typename T>
	int count() const {
		return static_cast<int>(std::count_if(events.begin(), events.end(), [](const auto& event) { return std::holds_alternative<T>(event); }));
	}
	std::vector<bool> applied() const {
		std::vector<bool> out;
		for (const auto& event : events) {
			if (const auto* finished = std::get_if<ApplyFinished>(&event)) out.push_back(finished->ok);
		}
		return out;
	}
	void connect_uplink() {
		ASSERT_TRUE(driver->uplink().configure(Band::ghz5, kBackhaul, kTarget));
		run(5s);
		ASSERT_FALSE(driver->busy());
		system->interfaces["apclix0"].carrier = true;
		run(400ms);
	}

	std::unique_ptr<FakeSystem> owned_{std::make_unique<FakeSystem>()};
	FakeSystem* system{owned_.get()};
	std::unique_ptr<WifiDriver> driver;
	std::vector<RadioEvent> events;
	Time now{1000s};
	std::vector<std::string> seen_, seen_sets_;
	std::vector<FakeSystem::Write> seen_writes_;
};

TEST_F(MtWifi, DescribesRadiosAndNetworks) {
	start();
	const auto radios = driver->radio().radios();
	ASSERT_EQ(radios.size(), 2U);
	EXPECT_EQ(radios[0].name, kRadio2);
	EXPECT_EQ(radios[0].channel, 6);
	EXPECT_EQ(radios[1].op_class, 115);
	EXPECT_EQ(radios[1].ruid, ruid("rax0"));
	EXPECT_EQ(radios[1].tx_power_dbm, 23);
	const auto networks = driver->radio().networks();
	ASSERT_EQ(networks.size(), 2U);  // without the guest network
	EXPECT_EQ(networks[1].interface, "rax0");
	EXPECT_EQ(networks[1].config.ssid, "Home");
	EXPECT_EQ(networks[1].config.key, "");
	EXPECT_EQ(driver->descriptor(), 42);
	EXPECT_FALSE(driver->needs_restart());
	run(60s);
	EXPECT_TRUE(events.empty());
	EXPECT_EQ(system->count("uci"), 0);
	EXPECT_EQ(system->count("wifi"), 0);
	EXPECT_TRUE(system->sets.empty());
}

TEST_F(MtWifi, NeedsRestartUnlessEverythingSaysSo) {
	start();
	for (const auto* path : {"/etc/wireless/mediatek/mt7981.dbdc.b0.dat", "/etc/wireless/mediatek/mt7981.dbdc.b1.dat", "/var/run/meshd.mapmode"}) {
		const auto before = system->files[path];
		for (const auto* text : {"MapMode=1\n", "MapMode=0\n", "MapMode=33\n", "0\n", "1\n", ""}) {
			system->files[path] = text;
			run(10s + 200ms);
			EXPECT_TRUE(driver->needs_restart()) << path;
		}
		system->files.erase(path);
		run(10s + 200ms);
		EXPECT_TRUE(driver->needs_restart()) << path;
		system->files[path] = before;
		run(10s + 200ms);
		EXPECT_FALSE(driver->needs_restart());
	}
}

TEST_F(MtWifi, EqualSettingsDoNothing) {
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {kHome}}, {ruid("rax0"), {kHome}}}));
	EXPECT_FALSE(driver->busy());
	run(5s);
	EXPECT_EQ(system->count("uci"), 0);
	EXPECT_FALSE(system->files.contains(kBackup));
}

TEST_F(MtWifi, NetworksAndUplinkShareOneRestart) {
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {kHome, kBackhaul}}}));
	EXPECT_TRUE(driver->uplink().configure(Band::ghz5, kBackhaul, kTarget));
	EXPECT_TRUE(driver->busy());
	run(1s);
	EXPECT_FALSE(system->files.contains(kBackup));  // nothing of the user is changed
	EXPECT_TRUE(system->files.contains(kMarker));
	EXPECT_EQ(system->count("uci -q -t /var/run/meshd-uci batch"), 1);
	EXPECT_EQ(system->count("wifi reload"), 1);
	run(5s);
	EXPECT_TRUE(driver->busy());  // rax1 has not come up yet
	EXPECT_EQ(count<NetworksChanged>(), 0);
	EXPECT_EQ(count<ApplyFinished>(), 0);
	system->interfaces["rax1"].up = true;
	run(3400ms);
	EXPECT_FALSE(driver->busy());
	EXPECT_EQ(applied(), std::vector<bool>{true});
	EXPECT_EQ(count<NetworksChanged>(), 1);
	EXPECT_FALSE(system->files.contains(kMarker));
	EXPECT_EQ(system->interfaces["rax1"].role, 0x40);
	EXPECT_EQ(system->interfaces["rax0"].role, 0x20);
	EXPECT_EQ(driver->radio().networks().size(), 3U);
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {kHome, kBackhaul}}}));
	run(30s);
	EXPECT_EQ(system->count("uci"), 1);
	EXPECT_EQ(system->count("wifi"), 1);
	EXPECT_EQ(system->count("iwinfo"), 0);
}

TEST_F(MtWifi, RoleIsSetAgainAfterEveryRestartOfWifi) {
	auto both = kHome;
	both.backhaul = true;
	start();
	system->files["/var/run/meshd-uci/wireless"] = "wireless.old='left over'\n";
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {both}}}));
	run(11s);
	EXPECT_EQ(system->count("wifi"), 0);
	EXPECT_EQ(system->files.at("/var/run/meshd-uci/wireless"), "");
	EXPECT_EQ(system->interfaces["rax0"].role, 0x60);
	system->interfaces["rax0"].role = 0x20;
	send(link_message(7, 1, name_attribute("rax0")));
	run(1s);
	EXPECT_EQ(system->interfaces["rax0"].role, 0x60);
	// Also where the driver does not tell the role: once per restart.
	system->can_read_role = false;
	system->sets.clear();
	run(30s);
	EXPECT_TRUE(system->sets.empty());
	system->interfaces["rax0"].up = false;
	run(11s);
	system->interfaces["rax0"].up = true;
	run(11s);
	EXPECT_EQ(system->sets, (std::vector<std::string>{"rax0 bhbss=1", "rax0 fhbss=1", "rax0 DisConnectAllSta=3"}));
}

TEST_F(MtWifi, NoRoleWithoutTheMultiApMode) {
	system->files["/var/run/meshd.mapmode"] = "0";
	auto both = kHome;
	both.backhaul = true;
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {both}}}));
	run(30s);
	EXPECT_TRUE(system->sets.empty());
}

TEST_F(MtWifi, UnfinishedRestartIsMadeUpFor) {
	system->files[kMarker] = "1\n";
	start();
	run(1s);
	EXPECT_EQ(system->count("wifi reload"), 1);
	EXPECT_EQ(system->count("uci"), 0);
	run(5s);
	EXPECT_FALSE(driver->busy());
	EXPECT_FALSE(system->files.contains(kMarker));
}

TEST_F(MtWifi, PartialWriteIsRepeatedBeforeTheRestart) {
	auto network = kHome;
	network.ssid = "New";
	system->uci_limit = 1;
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}, {ruid("rax0"), {network}}}));
	run(1s);
	EXPECT_EQ(system->count("uci"), 2);
	EXPECT_EQ(system->count("wifi"), 1);
	run(5s);
	EXPECT_EQ(driver->radio().networks()[1].config.ssid, "New");
}

TEST_F(MtWifi, FailingUciGivesUpWithoutARestart) {
	auto network = kHome;
	network.ssid = "New";
	system->uci_failures = 100;
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(10s);
	EXPECT_EQ(system->count("uci"), 3);
	EXPECT_EQ(system->count("wifi"), 0);
	EXPECT_FALSE(driver->busy());
	EXPECT_FALSE(system->files.contains(kMarker));
}

TEST_F(MtWifi, HangingUciIsStopped) {
	auto network = kHome;
	network.ssid = "New";
	system->manual = {"uci"};
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(100s);
	EXPECT_EQ(system->count("uci"), 3);
	EXPECT_FALSE(driver->busy());
}

TEST_F(MtWifi, NothingIsChangedWithoutABackup) {
	auto network = kHome;
	network.ssid = "New";
	system->can_write = false;
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(5s);
	EXPECT_EQ(system->count("uci"), 0);
	EXPECT_FALSE(driver->busy());
}

TEST_F(MtWifi, Restore) {
	auto network = kHome;
	network.ssid = "New";
	start();
	EXPECT_FALSE(driver->restore_previous());
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(5s);
	EXPECT_EQ(driver->radio().networks()[0].config.ssid, "New");
	EXPECT_TRUE(driver->restore_previous());
	run(5s);
	EXPECT_EQ(driver->radio().networks()[0].config.ssid, "Home");
	EXPECT_EQ(system->count("wifi"), 2);
	EXPECT_FALSE(driver->restore_previous());
}

TEST_F(MtWifi, RefusesUnknownRadiosAndBadSettings) {
	start();
	EXPECT_FALSE(driver->radio().apply({{MacAddr{}, {kHome}}}));
	auto network = kHome;
	network.key = "x";
	EXPECT_FALSE(driver->radio().apply({{ruid("ra0"), {network}}}));
	EXPECT_FALSE(driver->busy());
	EXPECT_EQ(logged.find("找不到"), std::string::npos);
}

TEST_F(MtWifi, StationsComeAndGo) {
	start();
	run(400ms);
	send(wapp_event(8, 7, client_info({.seconds = 0, .tx = 0, .rx = 0})));
	EXPECT_EQ(std::get<StationJoined>(events.at(0)).bssid, ruid("rax0"));
	EXPECT_TRUE(driver->radio().stations().at(0).supports_btm);
	run(3200ms);
	send(wapp_event(6, 7, client_info({.seconds = 3, .four_address = true})));
	send(wapp_event(6, 5, client_info({.mac = {{2, 9, 9, 9, 9, 9}}})));  // on the guest network
	send(wapp_event(7, 7, {}));
	ASSERT_EQ(driver->radio().stations().size(), 1U);
	EXPECT_EQ(driver->radio().stations()[0].tx_bytes, 1000U);
	EXPECT_TRUE(driver->radio().stations()[0].is_backhaul);
	send(wapp_event(9, 7, client_info({})));
	EXPECT_EQ(std::get<StationLeft>(events.back()).reason, 8);
	EXPECT_EQ(events.size(), 2U);
	EXPECT_TRUE(driver->radio().stations().empty());
}

TEST_F(MtWifi, LostMessagesDoNotRemoveStations) {
	start();
	run(400ms);
	send(wapp_event(8, 7, client_info({.seconds = 0})));
	run(3s);
	system->writes.clear();
	send({});  // the kernel says that some were lost
	send(wapp_event(7, 7, {}));
	EXPECT_EQ(driver->radio().stations().size(), 1U);
	run(200ms);
	ASSERT_FALSE(system->writes.empty());  // and everything is asked again
	EXPECT_EQ(system->writes[0].data[0], 7);
	send(wapp_event(7, 7, {}));
	EXPECT_EQ(count<StationLeft>(), 1);
}

TEST_F(MtWifi, UtilizationAndChannel) {
	start();
	run(400ms);
	send(wapp_event(15, 7, {99}));
	EXPECT_EQ(driver->radio().channel_utilization(ruid("rax0")), 99);
	EXPECT_EQ(driver->radio().channel_utilization(ruid("ra0")), 0);
	system->channel5 = 149;
	send(wapp_event(26, 0, {7, 0, 0, 0, 149, 125}));
	run(1s);
	ASSERT_EQ(count<ChannelChanged>(), 1);
	EXPECT_EQ(driver->radio().radios()[1].channel, 149);
	EXPECT_EQ(count<NetworksChanged>(), 0);
	EXPECT_TRUE(driver->radio().set_channel(ruid("rax0"), 44));
	EXPECT_EQ(system->count("iwpriv rax0 set Channel=44"), 1);
	EXPECT_FALSE(driver->radio().set_channel(ruid("rax0"), 6));
	EXPECT_FALSE(driver->radio().set_channel(ruid("rax0"), 37));
	EXPECT_FALSE(driver->radio().set_channel(MacAddr{}, 44));
}

TEST_F(MtWifi, SteeringCommands) {
	start();
	run(400ms);
	auto& radio = driver->radio();
	const auto here = ruid("rax0");
	EXPECT_FALSE(radio.send_btm({kPhone, here, {}}));
	EXPECT_FALSE(radio.disconnect(kPhone, here));
	send(wapp_event(8, 7, client_info({})));
	system->writes.clear();
	EXPECT_TRUE(radio.send_btm({kPhone, here, {{ruid("ra0"), 81, 6}}}));
	EXPECT_EQ(system->writes.back().oid, 0x894A);
	EXPECT_EQ(system->writes.back().interface, "rax0");
	EXPECT_TRUE(radio.request_beacon_report({kPhone, 115, 36, MacAddr{}, "Home"}));
	EXPECT_EQ(system->writes.back().oid, 0x894C);
	EXPECT_EQ(system->writes.back().data.size(), 146U);
	EXPECT_FALSE(radio.disconnect(kPhone, ruid("ra0")));  // would hit the good connection
	EXPECT_TRUE(radio.disconnect(kPhone, here));
	EXPECT_EQ(system->sets.back(), "rax0 DisConnectSta=" + kPhone.str());

	Bytes body;
	le32(body, 7);
	append(body, Bytes(kPhone.octets.begin(), kPhone.octets.end()));
	le32(body, 2);
	append(body, {1, 0});
	send(custom_event(0x093A, body));
	EXPECT_EQ(std::get<BtmResponse>(events.back()).bssid, here);
	EXPECT_EQ(std::get<BtmResponse>(events.back()).status, 1);
}

TEST_F(MtWifi, BlocksEndByThemselvesAndSurviveARestart) {
	start();
	run(400ms);
	auto& radio = driver->radio();
	system->set_error = EINVAL;  // "not connected", but the entry is there
	EXPECT_TRUE(radio.block(kPhone, ruid("rax0"), 20s));
	system->set_error = 0;
	system->interfaces["rax0"].up = false;
	run(11s);
	system->interfaces["rax0"].up = true;
	system->sets.clear();
	send(link_message(7, 1, name_attribute("rax0")));
	run(1s);
	EXPECT_TRUE(system->did_set("rax0 BlAdd=" + kPhone.str()));
	EXPECT_FALSE(system->did_set("rax0 BlDel=" + kPhone.str()));
	run(10s);
	EXPECT_TRUE(system->did_set("rax0 BlDel=" + kPhone.str()));
	system->set_error = ENETDOWN;
	EXPECT_FALSE(radio.block(kPhone, ruid("rax0"), 20s));
	EXPECT_FALSE(radio.block(MacAddr{}, ruid("rax0"), 20s));
}

TEST_F(MtWifi, UplinkConnectsProbesAndJoins) {
	start();
	auto& uplink = driver->uplink();
	EXPECT_FALSE(uplink.associated());
	uplink.reconnect();
	EXPECT_EQ(system->count("iwpriv"), 0);
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	EXPECT_TRUE(uplink.associated());
	EXPECT_TRUE(uplink.cable_connected());
	// A port of a VLAN does not lead to the home network.
	system->files[kSeparatePorts] = "lan1\nlan2\nlan3\nlan4\neth1\nra1\n";
	EXPECT_FALSE(uplink.cable_connected());
	EXPECT_FALSE(uplink.port_settling());
	system->files.erase(kSeparatePorts);
	EXPECT_FALSE(uplink.four_address());
	system->commands.clear();
	uplink.reconnect();
	EXPECT_EQ(system->count("iwpriv"), 0);  // it would cut the connection

	system->manual = {"arping"};
	uplink.start_probe();
	EXPECT_TRUE(system->addresses.contains("apclix0 169.254.1.11"));
	EXPECT_FALSE(uplink.probe_result());
	EXPECT_FALSE(uplink.set_bridged(true));  // not in the middle of it
	system->end("arping -D -q -c 3 -w 3 -I br-lan 169.254.1.11", 0);
	driver->dispatch(now);
	EXPECT_EQ(uplink.probe_result(), false);
	EXPECT_FALSE(uplink.probe_result());
	EXPECT_TRUE(system->addresses.empty());

	system->manual.clear();
	system->commands.clear();
	EXPECT_TRUE(uplink.set_bridged(true));
	EXPECT_FALSE(uplink.bridged());
	run(400ms);
	EXPECT_TRUE(uplink.bridged());
	ASSERT_GE(system->commands.size(), 2U);
	EXPECT_EQ(system->commands[0], "nft -f -");  // the guard comes first
	EXPECT_EQ(system->commands[1], "bridge + apclix0");
	run(6s);
	EXPECT_EQ(system->count("arping -U -q -c 2 -I br-lan -s 192.0.2.1 192.0.2.1"), 1);
	EXPECT_GE(system->count("arping -D -q -c 1 -w 1 -I br-lan 169.254.0.1"), 1);
	EXPECT_FALSE(uplink.loop_detected());
	system->counter = "3";
	run(1400ms);
	EXPECT_TRUE(uplink.loop_detected());
	EXPECT_FALSE(uplink.loop_detected());
	EXPECT_TRUE(uplink.set_bridged(false));
	EXPECT_FALSE(uplink.bridged());
}

TEST(SeparatePorts, WholeNamesOnly) {
	EXPECT_TRUE(separate_port("lan1\nra1\n", "ra1"));
	EXPECT_TRUE(separate_port("lan1\nra1", "ra1"));
	EXPECT_FALSE(separate_port("lan1\nra10\n", "ra1"));
	EXPECT_FALSE(separate_port("", "ra1"));
}

TEST_F(MtWifi, ProbeErrsToTheSameNetwork) {
	start();
	auto& uplink = driver->uplink();
	uplink.start_probe();
	EXPECT_EQ(uplink.probe_result(), true);  // nothing to ask with
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	for (const int status : {1, 2, 127, -1}) {
		system->arping_status = status;
		uplink.start_probe();
		run(400ms);
		EXPECT_EQ(uplink.probe_result(), true) << status;
	}
	system->arping_status = 0;
	system->manual = {"arping"};
	uplink.start_probe();
	system->interfaces["apclix0"].carrier = false;
	system->end("arping", 0);
	run(400ms);
	EXPECT_EQ(uplink.probe_result(), true);  // the uplink was lost meanwhile
}

TEST_F(MtWifi, ProbeWaitsUntilTheGuardIsGone) {
	start();
	auto& uplink = driver->uplink();
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	EXPECT_TRUE(uplink.set_bridged(true));
	run(400ms);
	system->manual = {"nft"};
	system->commands.clear();
	uplink.set_bridged(false);
	uplink.start_probe();
	run(400ms);
	EXPECT_EQ(system->count("arping -D -q -c 3"), 0);
	system->end("nft -f -", 0);
	run(400ms);
	EXPECT_EQ(system->count("arping -D -q -c 3"), 1);
}

TEST_F(MtWifi, NeverBridgedWithoutTheGuard) {
	start();
	auto& uplink = driver->uplink();
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	system->manual = {"nft"};
	EXPECT_TRUE(uplink.set_bridged(true));
	system->end("nft -f -", 1);
	run(400ms);
	EXPECT_FALSE(uplink.bridged());
	EXPECT_EQ(system->count("bridge +"), 0);
	EXPECT_FALSE(uplink.set_bridged(true));
}

TEST_F(MtWifi, ACancelledJoinDoesNotHappen) {
	start();
	auto& uplink = driver->uplink();
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	system->manual = {"nft"};
	EXPECT_TRUE(uplink.set_bridged(true));
	uplink.set_bridged(false);
	system->end("nft -f -", 0);
	run(400ms);
	EXPECT_EQ(system->count("bridge +"), 0);
}

TEST_F(MtWifi, FourAddressNeedsAFreshAnswer) {
	start();
	auto& uplink = driver->uplink();
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	run(2s);
	const auto asked = std::find_if(system->writes.begin(), system->writes.end(), [](const auto& write) { return write.data[0] == 13; });
	ASSERT_NE(asked, system->writes.end());
	EXPECT_EQ(asked->interface, "apclix0");
	EXPECT_EQ(asked->data[2], 10);
	send(wapp_event(17, 9, client_info({.four_address = true})));  // of the other radio
	EXPECT_FALSE(uplink.four_address());
	send(wapp_event(17, 10, client_info({.four_address = false})));
	EXPECT_FALSE(uplink.four_address());
	send(wapp_event(17, 10, client_info({.four_address = true})));
	EXPECT_TRUE(uplink.four_address());
	run(9s);  // some answers get lost
	EXPECT_TRUE(uplink.four_address());
	run(3s);
	EXPECT_FALSE(uplink.four_address());
	send(wapp_event(17, 10, client_info({.four_address = true})));
	EXPECT_TRUE(uplink.four_address());
	send(wapp_event(17, 10, client_info({.four_address = false})));
	EXPECT_FALSE(uplink.four_address());
	send(wapp_event(17, 10, client_info({.four_address = true})));
	send(wapp_event(28, 10, {10, 0, 0, 0, 0, 0, 0, 0, 0, 0}));  // disconnected
	EXPECT_FALSE(uplink.four_address());
}

TEST_F(MtWifi, UplinkAcceptsOnlyItsAccessPoint) {
	start();
	auto& uplink = driver->uplink();
	EXPECT_FALSE(uplink.configure(Band::ghz5, kBackhaul, {MacAddr{}, 44}));
	EXPECT_FALSE(driver->busy());
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	EXPECT_TRUE(uplink.set_bridged(true));
	run(6s);
	send(wapp_event(17, 10, client_info({.four_address = true})));
	ASSERT_TRUE(uplink.bridged());
	system->commands.clear();
	system->peer_mac = MacAddr{{2, 0xAB, 0, 0, 0, 2}};
	EXPECT_FALSE(uplink.associated());
	EXPECT_FALSE(uplink.four_address());
	send(wapp_event(28, 10, {10, 0, 0, 0, 1, 0, 0, 0, 0, 1}));  // at once, not only with the next tick
	EXPECT_FALSE(uplink.bridged());
	EXPECT_FALSE(uplink.set_bridged(true));
	run(400ms);
	run(20s);
	EXPECT_GE(system->count("iwpriv apclix0 set ApCliBssid=02:ab:00:00:00:01"), 1);
	EXPECT_LE(system->count("iwpriv apclix0 set ApCliEnable=1"), 2);
	system->peer_mac = kAbove;
	EXPECT_TRUE(uplink.associated());
}

TEST_F(MtWifi, UplinkMovesToAnotherAccessPoint) {
	start();
	auto& uplink = driver->uplink();
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	const MacAddr other{{2, 0xAB, 0, 0, 0, 2}};
	EXPECT_TRUE(uplink.configure(Band::ghz5, kBackhaul, {other, 44}));
	system->commands.clear();
	run(2s);
	EXPECT_EQ(system->count("wifi reload"), 0);
	EXPECT_EQ(system->count("iwpriv apclix0 set ApCliBssid=02:ab:00:00:00:02"), 1);
	EXPECT_FALSE(uplink.associated());
	system->peer_mac = other;
	EXPECT_TRUE(uplink.associated());
}

TEST_F(MtWifi, ConnectsWithoutTheSearchOfTheDriver) {
	start();
	ASSERT_TRUE(driver->uplink().configure(Band::ghz5, kBackhaul, kTarget));
	run(5s);
	std::vector<std::string> steps;
	for (const auto& command : system->commands) {
		if (command.starts_with("iwpriv")) steps.push_back(command);
	}
	const std::vector<std::string> expected{
	    "iwpriv apclix0 set ApCliAutoConnect=0",           "iwpriv apclix0 set ApCliEnable=0", "iwpriv rax0 set Channel=44",
	    "iwpriv apclix0 set ApCliBssid=02:ab:00:00:00:01", "iwpriv apclix0 set ApCliEnable=1",
	};
	EXPECT_EQ(steps, expected);
	// A scan that was still running has moved the radio: put it back.
	system->channel5 = 149;
	system->commands.clear();
	run(20s);
	EXPECT_EQ(system->count("iwpriv rax0 set Channel=44"), 1);
	run(300s);
	EXPECT_LE(system->count("iwpriv apclix0 set ApCliEnable=1"), 7);
	EXPECT_EQ(system->count("iwpriv apclix0 set ApCliAutoConnect=3"), 0);
	EXPECT_EQ(system->count("wifi"), 0);
	// Once connected the search is ended for sure, and nothing else is sent.
	system->commands.clear();
	system->interfaces["apclix0"].carrier = true;
	run(10s);
	EXPECT_EQ(system->count("iwpriv"), 1);
	EXPECT_EQ(system->count("iwpriv apclix0 set ApCliAutoConnect=0"), 1);
}

TEST_F(MtWifi, NeverEnabledWithoutItsBssid) {
	system->manual = {"iwpriv"};
	start();
	ASSERT_TRUE(driver->uplink().configure(Band::ghz5, kBackhaul, kTarget));
	run(5s);
	for (int i{0}; i < 3; ++i) {
		system->end("iwpriv", 0);
		run(200ms);
	}
	EXPECT_EQ(system->count("iwpriv apclix0 set ApCliBssid"), 1);
	system->end("iwpriv apclix0 set ApCliBssid", 1);
	run(2s);
	EXPECT_EQ(system->count("iwpriv apclix0 set ApCliEnable=1"), 0);
}

TEST_F(MtWifi, UplinkFollowsTheChannelAbove) {
	start();
	auto& uplink = driver->uplink();
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	EXPECT_TRUE(uplink.set_bridged(true));
	run(5s);
	ASSERT_TRUE(uplink.bridged());
	system->commands.clear();
	system->channel5 = 149;  // by the announcement of the unit above
	EXPECT_TRUE(uplink.configure(Band::ghz5, kBackhaul, {kAbove, 149}));
	run(5s);
	EXPECT_FALSE(driver->busy());
	EXPECT_TRUE(uplink.bridged());
	EXPECT_EQ(system->count("wifi"), 0);
	EXPECT_EQ(system->count("iwpriv"), 0);
	EXPECT_EQ(system->count("uci"), 1);
	EXPECT_FALSE(driver->radio().set_channel(ruid("rax0"), 36));
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {kHome}}}));
	run(5s);
	EXPECT_EQ(system->count("uci"), 1);
	uplink.disable();
	run(5s);
	EXPECT_EQ(WirelessConfig::parse(system->files["/etc/config/wireless"])->section(kRadio5)->get("channel"), "36");
	EXPECT_EQ(system->count("wifi"), 1);
}

TEST_F(MtWifi, UplinkRefusesChannels) {
	system->offered = {36, 44};
	start();
	auto& uplink = driver->uplink();
	for (const int channel : {0, 48, 52, 100, 149, 6}) {
		EXPECT_FALSE(uplink.configure(Band::ghz5, kBackhaul, {kAbove, static_cast<std::uint8_t>(channel)})) << channel;
	}
	EXPECT_FALSE(driver->busy());
	EXPECT_TRUE(uplink.configure(Band::ghz5, kBackhaul, kTarget));
}

TEST_F(MtWifi, ControllerOffersOnlyItsBackhaulNetwork) {
	start();
	const auto before = system->files["/etc/config/wireless"];
	system->interfaces["rax1"].up = true;
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {kBackhaul}}}));
	run(5s);
	EXPECT_EQ(applied(), std::vector<bool>{true});
	EXPECT_FALSE(system->files.contains(kBackup));
	const auto networks = driver->radio().networks();
	ASSERT_EQ(networks.size(), 3U);
	auto expected = kBackhaul;
	expected.key.clear();
	EXPECT_EQ(networks[2].config, expected);
	EXPECT_EQ(networks[2].interface, "rax1");
	EXPECT_EQ(networks[2].ruid, ruid("rax0"));
	EXPECT_EQ(networks[1].config.ssid, "Home");
	EXPECT_EQ(system->interfaces["rax1"].role, 0x40);
	EXPECT_EQ(system->interfaces["rax0"].role, 0x20);
	EXPECT_TRUE(system->did_set("rax1 DisConnectAllSta=3"));
	EXPECT_FALSE(system->did_set("rax0 DisConnectAllSta=3"));
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {kBackhaul}}}));
	run(5s);
	EXPECT_EQ(applied(), (std::vector<bool>{true, true}));
	EXPECT_EQ(system->count("wifi"), 1);
	// There is no copy of the settings, but something of ours to remove.
	EXPECT_TRUE(driver->restore_previous());
	run(5s);
	EXPECT_EQ(WirelessConfig::parse(system->files["/etc/config/wireless"])->sections().size(), WirelessConfig::parse(before)->sections().size());
	EXPECT_FALSE(driver->restore_previous());
}

// Otherwise the driver forgets who is behind a wireless uplink with each broadcast.
class BackhaulPort : public MtWifi {
protected:
	void offer(const std::vector<BssConfig>& networks) {
		start();
		system->interfaces["rax1"].up = true;
		system->hairpins = {{"ra0", true}, {"rax0", true}, {"rax1", true}, {"lan1", false}};
		EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), networks}}));
		run(5s);
		EXPECT_EQ(applied(), std::vector<bool>{true});
	}
	static std::map<std::string, bool> with_backhaul(bool on) { return {{"ra0", true}, {"rax0", true}, {"rax1", on}, {"lan1", false}}; }
};

TEST_F(BackhaulPort, SendsNothingBack) {
	offer({kBackhaul});
	EXPECT_EQ(system->hairpins, with_backhaul(false));
	// netifd has added the port again, told by the kernel or not.
	system->hairpins["rax1"] = true;
	send(link_message(8, 1, name_attribute("rax1")));
	run(1s);
	EXPECT_EQ(system->hairpins, with_backhaul(false));
	system->hairpins["rax1"] = true;
	run(11s);
	EXPECT_EQ(system->hairpins, with_backhaul(false));
	system->hairpins.erase("rax1");
	run(11s);
	EXPECT_FALSE(system->hairpins.contains("rax1"));
}

TEST_F(BackhaulPort, OtherNetworksKeepIt) {
	auto extra = kBackhaul;
	extra.fronthaul = true;
	auto both = kHome;
	both.backhaul = true;
	offer({both, extra});
	run(30s);
	EXPECT_EQ(system->hairpins, with_backhaul(true));
}

TEST_F(BackhaulPort, IsRestoredWhenItIsNoBackhaulAnyMore) {
	offer({kBackhaul});
	auto extra = kBackhaul;
	extra.fronthaul = true;
	extra.backhaul = false;
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {kHome, extra}}}));
	run(5s);
	EXPECT_EQ(system->hairpins, with_backhaul(true));
}

TEST_F(BackhaulPort, IsRestoredWithTheSettings) {
	offer({kBackhaul});
	EXPECT_TRUE(driver->restore_previous());
	run(5s);
	EXPECT_EQ(system->hairpins, with_backhaul(true));
}

TEST_F(BackhaulPort, FailureIsLoggedAndTriedAgain) {
	system->can_set_hairpin = false;
	offer({kBackhaul});
	EXPECT_NE(logged.find("rax1"), std::string::npos);
	EXPECT_EQ(system->hairpins, with_backhaul(true));
	system->can_set_hairpin = true;
	run(11s);
	EXPECT_EQ(system->hairpins, with_backhaul(false));
}

TEST_F(MtWifi, StationsJoinAgainAfterTheBackhaulRoleIsSet) {
	auto both = kHome;
	both.backhaul = true;
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {both}}}));
	run(1s);
	const auto kicks = [&] { return std::count(system->sets.begin(), system->sets.end(), "rax0 DisConnectAllSta=3"); };
	EXPECT_EQ(kicks(), 1);
	EXPECT_EQ(system->sets.back(), "rax0 DisConnectAllSta=3");  // only then
	run(60s);
	EXPECT_EQ(kicks(), 1);
	system->interfaces["rax0"].role = 0x20;  // Wi-Fi was restarted by somebody
	run(11s);
	EXPECT_EQ(system->interfaces["rax0"].role, 0x60);
	EXPECT_EQ(kicks(), 2);
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {kHome}}}));
	run(11s);
	EXPECT_EQ(system->interfaces["rax0"].role, 0x20);
	EXPECT_EQ(kicks(), 2);
}

TEST_F(MtWifi, FailedApplyLeavesNothingBehind) {
	auto network = kHome;
	network.ssid = "New";
	network.key = "newpassword";
	system->uci_refuses = ".key=";
	start();
	const auto before = system->files["/etc/config/wireless"];
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(10s);
	EXPECT_EQ(system->count("uci"), 3);
	EXPECT_EQ(applied(), std::vector<bool>{false});
	EXPECT_EQ(system->files["/etc/config/wireless"], before);
	EXPECT_EQ(system->files["/var/run/meshd-uci/wireless"], "");
	EXPECT_FALSE(system->files.contains(kBackup));
	EXPECT_EQ(system->count("wifi"), 0);
	EXPECT_FALSE(system->files.contains(kMarker));
	system->uci_refuses.clear();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(10s);
	EXPECT_EQ(applied(), (std::vector<bool>{false, true}));
}

TEST_F(MtWifi, FailedApplyStillMakesUpForTheOldRestart) {
	auto network = kHome;
	network.ssid = "New";
	system->uci_failures = 100;
	system->files[kMarker] = "1\n";
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(10s);
	EXPECT_EQ(applied(), std::vector<bool>{false});
	EXPECT_EQ(system->count("wifi"), 1);
	EXPECT_FALSE(system->files.contains(kMarker));
}

TEST_F(MtWifi, ApplyFinishedOncePerWish) {
	auto network = kHome;
	network.ssid = "New";
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {kHome}}}));  // in force already
	EXPECT_TRUE(events.empty());                                   // never from within the call
	run(400ms);
	EXPECT_EQ(applied(), std::vector<bool>{true});
	EXPECT_FALSE(driver->radio().apply({{MacAddr{}, {kHome}}}));
	run(400ms);
	EXPECT_EQ(applied().size(), 1U);
	// The second one replaces the first, which is being written.
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(400ms);
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {kHome}}}));
	run(20s);
	EXPECT_EQ(applied(), (std::vector<bool>{true, true}));
	EXPECT_EQ(driver->radio().networks()[0].config.ssid, "Home");
	// networks() tells the new ones when the event comes.
	std::string seen;
	driver->radio().on_event([&](const RadioEvent& event) {
		if (std::holds_alternative<ApplyFinished>(event)) seen = driver->radio().networks()[0].config.ssid;
	});
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(10s);
	EXPECT_EQ(seen, "New");
}

TEST_F(MtWifi, FailedReloadIsRepeatedWithTheNextApply) {
	auto network = kHome;
	network.ssid = "New";
	system->manual = {"wifi"};
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(1s);
	system->end("wifi", 1);
	run(30s);
	EXPECT_EQ(applied(), std::vector<bool>{false});
	EXPECT_EQ(system->count("wifi"), 1);
	EXPECT_TRUE(system->files.contains(kMarker));
	system->manual.clear();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(30s);
	EXPECT_EQ(applied(), (std::vector<bool>{false, true}));
	EXPECT_EQ(system->count("wifi"), 2);
	EXPECT_FALSE(system->files.contains(kMarker));
}

TEST_F(MtWifi, MissingInterfaceIsNoSuccess) {
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("rax0"), {kBackhaul}}}));  // rax1 never comes up
	run(118s);
	EXPECT_TRUE(driver->busy());
	run(5s);
	EXPECT_FALSE(driver->busy());
	EXPECT_EQ(applied(), std::vector<bool>{false});
}

TEST_F(MtWifi, OldInterfacesAreNotTakenForTheNewOnes) {
	auto network = kHome;
	network.ssid = "New";
	system->replaces = 0;  // netifd takes its time
	start();
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(8s);
	EXPECT_TRUE(driver->busy());
	system->replacing = 20;
	run(4s);
	EXPECT_TRUE(driver->busy());
	run(2s);
	EXPECT_TRUE(driver->busy());
	run(2s);
	EXPECT_FALSE(driver->busy());
	EXPECT_EQ(applied(), std::vector<bool>{true});
	// A change that needs no new interface ends as well.
	network.ssid = "Newer";
	EXPECT_TRUE(driver->radio().apply({{ruid("ra0"), {network}}}));
	run(14s);
	EXPECT_TRUE(driver->busy());
	run(2s);
	EXPECT_FALSE(driver->busy());
	EXPECT_EQ(applied(), (std::vector<bool>{true, true}));
}

TEST_F(MtWifi, UplinkWithoutFourAddressJoinsAgain) {
	start();
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	const auto joins = [&] { return system->count("iwpriv apclix0 set ApCliEnable=1"); };
	system->commands.clear();
	run(14s);
	EXPECT_EQ(joins(), 0);
	run(3s);
	EXPECT_EQ(joins(), 1);
	EXPECT_EQ(system->count("iwpriv apclix0 set ApCliEnable=0"), 1);
	run(27s);
	EXPECT_EQ(joins(), 1);
	run(5s);
	EXPECT_EQ(joins(), 2);
	run(3h);
	EXPECT_GE(joins(), 18);
	EXPECT_LE(joins(), 25);  // every ten minutes in the end
	const auto before = joins();
	for (int i{0}; i < 200; ++i) {
		send(wapp_event(17, 10, client_info({.four_address = true})));
		run(6s);
	}
	EXPECT_EQ(joins(), before);
	run(18s);  // the answers count for a while, then it is given time
	EXPECT_EQ(joins(), before);
	run(4s);
	EXPECT_EQ(joins(), before + 1);  // and soon again after it had worked
}

TEST_F(MtWifi, FourAddressIsNotDemandedWithoutTheMultiApMode) {
	system->files["/var/run/meshd.mapmode"] = "0";
	start();
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	system->commands.clear();
	run(1h);
	EXPECT_EQ(system->count("iwpriv apclix0 set ApCliEnable"), 0);
}

TEST_F(MtWifi, RepeaterModeTakesOver) {
	start();
	auto& uplink = driver->uplink();
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	EXPECT_TRUE(uplink.set_bridged(true));
	run(2s);
	ASSERT_TRUE(uplink.bridged());
	system->commands.clear();
	auto& text = system->files["/etc/config/wireless"];
	text = run_uci(text, "set wireless.repeater.disabled='0'\n");
	run(11s);
	EXPECT_EQ(system->count("bridge - apclix0"), 1);
	EXPECT_EQ(system->count("nft -f -"), 1);  // the guard goes as well
	uplink.disable();
	run(5s);
	EXPECT_EQ(WirelessConfig::parse(text)->section("meshd_uplink"), nullptr);
	EXPECT_EQ(system->count("wifi reload"), 1);
}

// An uplink without a cable whose access point has gone.
class SiteSurveyFallback : public MtWifi {
protected:
	void lose_uplink() {
		start();
		system->interfaces["lan1"].carrier = false;
		connect_uplink();
		ASSERT_TRUE(driver->uplink().associated());
		system->interfaces["apclix0"].carrier = false;
		system->commands.clear();
	}
	int surveys() const { return system->count("iwpriv rax0 set SiteSurvey=1"); }
	std::string configured_channel() { return WirelessConfig::parse(system->files["/etc/config/wireless"])->section(kRadio5)->get("channel"); }

	const MacAddr other_{{2, 0xAB, 0, 0, 0, 2}};
};

TEST_F(SiteSurveyFallback, FindsTheAccessPointOnItsNewChannel) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	// More than one buffer of the driver, and the backhaul network is hidden.
	for (int i{0}; i < 45; ++i) system->survey.push_back(survey_record(i, 36, "mesh-back", other_));
	system->survey.push_back(survey_record(45, 149, "", kAbove));
	run(179s);
	EXPECT_EQ(surveys(), 0);
	run(61s);
	EXPECT_EQ(surveys(), 1);
	run(15s);
	const auto& commands = system->commands;
	const auto at = std::find(commands.begin(), commands.end(), "iwpriv rax0 set SiteSurvey=1");
	const std::vector<std::string> expected{
	    "iwpriv rax0 set SiteSurvey=1",
	    "iwpriv rax0 get_site_survey",
	    "iwpriv rax0 get_site_survey 20",
	    "iwpriv rax0 get_site_survey 40",
	    "iwpriv rax0 get_site_survey 46",  // there is no more
	    "uci -q -t /var/run/meshd-uci batch",
	    "iwpriv apclix0 set ApCliAutoConnect=0",
	    "iwpriv apclix0 set ApCliEnable=0",
	    "iwpriv rax0 set Channel=149",
	    "iwpriv apclix0 set ApCliBssid=02:ab:00:00:00:01",
	    "iwpriv apclix0 set ApCliEnable=1",
	};
	EXPECT_EQ(std::vector<std::string>(at, commands.end()), expected);
	EXPECT_EQ(configured_channel(), "149");
	EXPECT_EQ(system->count("wifi"), 0);
	EXPECT_EQ(system->count("iwinfo"), 0);
	system->interfaces["apclix0"].carrier = true;
	run(3600s);
	EXPECT_TRUE(driver->uplink().associated());
	EXPECT_EQ(surveys(), 1);
	// The channel of the user is still known.
	driver->uplink().disable();
	run(5s);
	EXPECT_EQ(configured_channel(), "36");
}

TEST_F(SiteSurveyFallback, WaitsForTheScan) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	while (surveys() == 0) run(200ms);
	system->commands.clear();
	run(7800ms);
	EXPECT_TRUE(system->commands.empty());
	run(800ms);
	EXPECT_EQ(system->count("iwpriv rax0 get_site_survey"), 1);
}

TEST_F(SiteSurveyFallback, OnTheOtherBand) {
	start();
	system->interfaces["lan1"].carrier = false;
	ASSERT_TRUE(driver->uplink().configure(Band::ghz2, kBackhaul, {kAbove, 1}));
	system->survey = {survey_record(0, 149, "mesh-back", other_), survey_record(1, 11, "mesh-back", kAbove)};
	const auto surveyed = [&] { return system->count("iwpriv ra0 set SiteSurvey=1"); };
	for (const auto end = now + 5min; surveyed() == 0 && now < end;) run(200ms);
	ASSERT_EQ(surveyed(), 1);
	run(4800ms);
	EXPECT_EQ(system->count("iwpriv ra0 get_site_survey"), 0);
	run(800ms);
	EXPECT_GE(system->count("iwpriv ra0 get_site_survey"), 1);
	run(10s);
	EXPECT_EQ(system->count("iwpriv ra0 set Channel=11"), 1);
	EXPECT_EQ(surveys(), 0);
}

TEST_F(SiteSurveyFallback, AcceptsOnlyThatAccessPointOnAnAllowedChannel) {
	system->offered = {36, 44, 48};
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	const std::vector<std::vector<std::string>> useless{
	    {},
	    {"garbage\n", std::string(5000, '1')},
	    {survey_record(0, 48, "mesh-back", other_)},
	    {survey_record(0, 48, "02:ab:00:00:00:01", other_)},
	    {survey_record(0, 44, "mesh-back", kAbove)},  // where we are
	    {survey_record(0, 52, "mesh-back", kAbove)},
	    {survey_record(0, 144, "mesh-back", kAbove)},
	    {survey_record(0, 157, "mesh-back", kAbove)},  // not offered
	    {survey_record(0, 6, "mesh-back", kAbove)},
	    {survey_record(0, 48, "mesh-back", kAbove), survey_record(1, 36, "mesh-back", kAbove)},
	};
	for (const auto& records : useless) {
		system->survey = records;
		const auto before = surveys();
		run(32min);
		EXPECT_GT(surveys(), before);
	}
	EXPECT_EQ(system->count("uci"), 0);
	EXPECT_EQ(system->count("wifi"), 0);
	EXPECT_EQ(system->count("iwpriv rax0 set Channel"), 0);
	EXPECT_EQ(configured_channel(), "44");
	system->survey = {survey_record(0, 48, "mesh-back", kAbove)};
	run(32min);
	EXPECT_EQ(configured_channel(), "48");
}

TEST_F(SiteSurveyFallback, BecomesRarer) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	std::vector<Time> times;
	for (int seen{0}; now < Time{1000s + 3h}; run(1s)) {
		if (surveys() == seen) continue;
		seen = surveys();
		times.push_back(now);
	}
	ASSERT_GE(times.size(), 6U);
	const std::vector<std::chrono::minutes> gaps{5min, 10min, 20min, 30min, 30min};
	for (std::size_t i{0}; i < gaps.size(); ++i) {
		EXPECT_GE(times[i + 1] - times[i], gaps[i] - 1s);
		EXPECT_LE(times[i + 1] - times[i], gaps[i] + 62s);  // the next turn of a connection attempt
	}
	// Short connections do not make it more frequent than every five minutes.
	const auto before = surveys();
	for (int i{0}; i < 15; ++i) {
		system->interfaces["apclix0"].carrier = true;
		run(5s);
		system->interfaces["apclix0"].carrier = false;
		run(235s);
	}
	EXPECT_GE(surveys() - before, 5);
	EXPECT_LE(surveys() - before, 12);
	// It never replaces the attempts.
	system->commands.clear();
	run(10min);
	EXPECT_GE(system->count("iwpriv apclix0 set ApCliEnable=1"), 8);
}

TEST_F(SiteSurveyFallback, NotWithACableOrWithoutAnUplink) {
	start();
	run(1h);
	EXPECT_EQ(system->count("iwpriv"), 0);
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	system->interfaces["apclix0"].carrier = false;
	run(1h);
	EXPECT_EQ(surveys(), 0);
	system->interfaces["lan1"].carrier = false;
	run(62s);
	EXPECT_EQ(surveys(), 1);
	driver->uplink().disable();
	run(1h);
	EXPECT_EQ(surveys(), 1);
}

TEST_F(SiteSurveyFallback, IgnoredWhenThingsChangedMeanwhile) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	system->survey = {survey_record(0, 149, "mesh-back", kAbove)};
	while (surveys() == 0) run(200ms);
	system->interfaces["lan1"].carrier = true;
	run(15s);
	EXPECT_GE(system->count("iwpriv rax0 get_site_survey"), 1);
	EXPECT_EQ(system->count("uci"), 0);
	EXPECT_EQ(configured_channel(), "44");
}

TEST_F(SiteSurveyFallback, SettingsWaitForTheScan) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	system->survey = {survey_record(0, 149, "mesh-back", kAbove)};
	while (surveys() == 0) run(200ms);
	system->commands.clear();
	EXPECT_TRUE(driver->uplink().configure(Band::ghz5, {"mesh-new", Security::wpa2, "backhaulkey", false, true}, {other_, 36}));
	run(7s);
	EXPECT_TRUE(driver->busy());
	EXPECT_TRUE(system->commands.empty());
	run(10s);
	EXPECT_FALSE(driver->busy());
	EXPECT_EQ(system->count("uci"), 1);
	EXPECT_EQ(system->count("wifi"), 1);
	EXPECT_EQ(configured_channel(), "36");  // of the newer wish
}

TEST_F(SiteSurveyFallback, NotDuringAnAttemptAndNotForever) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	run(60s);
	system->manual = {"iwpriv"};
	const auto stuck = [&] { return std::any_of(system->processes.begin(), system->processes.end(), [](const auto& entry) { return !entry.second.result; }); };
	while (!stuck()) run(200ms);
	// Every step hangs until it is stopped: never two of them at once.
	for (const auto end = now + 20min; now < end;) {
		run(200ms);
		const auto running = std::count_if(system->processes.begin(), system->processes.end(),
		                                   [](const auto& entry) { return entry.second.arguments[0] == "iwpriv" && !entry.second.result; });
		ASSERT_LE(running, 1);
	}
	EXPECT_GE(surveys(), 2);
	EXPECT_EQ(system->count("iwpriv rax0 get_site_survey"), 0);
	EXPECT_GE(system->count("iwpriv apclix0 set ApCliAutoConnect=0"), 10);
}

// The unit above has given its backhaul network another address.
class ChangedAddress : public SiteSurveyFallback {
protected:
	static MacAddr derived(int number) { return MacAddr{{0x02, 0xAB, 0, static_cast<std::uint8_t>(number << 4), 0, 1}}; }

	void lose_uplink() {
		SiteSurveyFallback::lose_uplink();
		system->on_air.emplace();
	}
	// Those that know the password get as far as a link with four addresses.
	void run_answering(std::chrono::milliseconds duration) {
		for (const auto end = now + duration; now < end;) {
			run(200ms);
			if (!system->interfaces["apclix0"].carrier) continue;
			send(wapp_event(17, 10, client_info({.four_address = know_the_key_.contains(system->peer_mac)})));
		}
	}
	void run_until_survey() {
		const auto before = surveys();
		for (const auto end = now + 40min; surveys() == before && now < end;) run_answering(200ms);
		ASSERT_EQ(surveys(), before + 1);
	}
	std::vector<std::string> tried() const {
		std::vector<std::string> out;
		for (const auto& command : system->commands) {
			constexpr std::string_view kStep{"iwpriv apclix0 set ApCliBssid="};
			if (command.starts_with(kStep) && (out.empty() || out.back() != command.substr(kStep.size()))) out.push_back(command.substr(kStep.size()));
		}
		return out;
	}
	std::optional<UplinkTarget> configured() {
		const auto uplink = WirelessConfig::parse(system->files["/etc/config/wireless"])->uplink();
		return uplink ? std::optional{uplink->target} : std::nullopt;
	}
	std::set<MacAddr> know_the_key_;
};

TEST_F(ChangedAddress, IsFoundAndSaved) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	system->survey = {survey_record(0, 44, "", derived(1)), survey_record(1, 149, "", derived(3))};
	system->on_air = std::set{derived(1), derived(3)};
	know_the_key_ = {derived(3)};
	ASSERT_NO_FATAL_FAILURE(run_until_survey());
	system->commands.clear();
	run_answering(10s);
	driver->uplink().reconnect();
	run_answering(10s);
	EXPECT_EQ(tried(), std::vector<std::string>{derived(1).str()});
	EXPECT_EQ(system->count("iwpriv apclix0 set ApCliEnable=1"), 1);  // it has its time without a disturbance
	EXPECT_TRUE(system->interfaces["apclix0"].carrier);               // it has a link, but not the password
	EXPECT_FALSE(driver->uplink().associated());
	EXPECT_FALSE(driver->uplink().set_bridged(true));
	EXPECT_EQ(system->count("uci"), 0);
	run_answering(20s);
	EXPECT_EQ(tried(), (std::vector<std::string>{derived(1).str(), derived(3).str()}));
	EXPECT_EQ(configured(), (UplinkTarget{derived(3), 149}));
	EXPECT_TRUE(driver->uplink().associated());
	EXPECT_EQ(system->count("uci"), 1);
	EXPECT_EQ(system->count("wifi"), 0);
	const auto joins = system->count("iwpriv apclix0 set ApCliEnable=1");
	run_answering(30min);
	EXPECT_TRUE(driver->uplink().associated());
	EXPECT_TRUE(driver->uplink().four_address());
	EXPECT_EQ(system->count("iwpriv apclix0 set ApCliEnable=1"), joins);
	EXPECT_EQ(system->count("bridge +"), 0);  // that is decided by the policy
	driver->uplink().disable();
	run(5s);
	EXPECT_EQ(configured_channel(), "36");
}

TEST_F(ChangedAddress, ReturnsToTheKnownOneWithoutAProof) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	// More than are tried, and all of them accept us without knowing the password.
	system->on_air.emplace();
	for (int i{1}; i < 6; ++i) {
		system->survey.push_back(survey_record(i - 1, 149, i % 2 == 0 ? "" : "mesh-back", derived(i)));
		system->on_air->insert(derived(i));
	}
	ASSERT_NO_FATAL_FAILURE(run_until_survey());
	system->commands.clear();
	run_answering(80s);
	EXPECT_EQ(tried(), (std::vector<std::string>{derived(1).str(), derived(2).str(), derived(3).str(), kAbove.str()}));
	EXPECT_EQ(system->channel5, 44);  // and to its channel
	EXPECT_EQ(system->count("uci"), 0);
	EXPECT_EQ(configured(), kTarget);
	system->on_air->insert(kAbove);
	run_answering(61s);
	EXPECT_TRUE(driver->uplink().associated());
}

TEST_F(ChangedAddress, OnlyPlausibleOnesAreTried) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	system->survey = {survey_record(0, 52, "", derived(1)), survey_record(1, 100, "", derived(2)), survey_record(2, 144, "", derived(3))};
	ASSERT_NO_FATAL_FAILURE(run_until_survey());
	run_answering(100s);
	EXPECT_EQ(tried(), std::vector<std::string>{kAbove.str()});
	system->offered = {36, 44, 48};
	const std::vector<std::vector<std::string>> none{
	    {survey_record(0, 48, "", other_)},               // of another unit
	    {survey_record(0, 48, "Neighbour", derived(1))},  // another network
	    {survey_record(0, 48, "", derived(1), "WPA2PSKWPA3PSK/AES")},
	    {survey_record(0, 48, "", derived(1), "OPEN/NONE")},
	    {survey_record(0, 149, "", derived(1))},  // not offered
	    {survey_record(0, 48, "", derived(1)), survey_record(1, 36, "", derived(1))},
	    {survey_record(0, 48, "", derived(1)), survey_record(1, 44, "", kAbove)},  // the known one is there
	};
	for (const auto& records : none) {
		system->survey = records;
		ASSERT_NO_FATAL_FAILURE(run_until_survey());
		run_answering(100s);
		EXPECT_EQ(tried(), std::vector<std::string>{kAbove.str()}) << records[0];
	}
	EXPECT_EQ(system->count("uci"), 0);
	// The old address may belong to another network of the same unit now.
	system->survey = {survey_record(0, 44, "Home", kAbove), survey_record(1, 48, "", derived(1))};
	system->on_air = std::set{derived(1)};
	know_the_key_ = {derived(1)};
	ASSERT_NO_FATAL_FAILURE(run_until_survey());
	run_answering(40s);
	EXPECT_EQ(configured(), (UplinkTarget{derived(1), 48}));
}

TEST_F(ChangedAddress, NewerSettingsWin) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	system->survey = {survey_record(0, 149, "", derived(1)), survey_record(1, 149, "", derived(3))};
	system->on_air = std::set{derived(1), derived(3), other_};
	know_the_key_ = {derived(3), other_};
	ASSERT_NO_FATAL_FAILURE(run_until_survey());
	run_answering(15s);
	ASSERT_EQ(tried().back(), derived(1).str());
	EXPECT_TRUE(driver->uplink().configure(Band::ghz5, kBackhaul, {other_, 36}));
	system->commands.clear();
	run_answering(60s);
	EXPECT_EQ(tried(), std::vector<std::string>{other_.str()});
	EXPECT_EQ(configured(), (UplinkTarget{other_, 36}));
	EXPECT_TRUE(driver->uplink().associated());
}

TEST_F(ChangedAddress, NewerSettingsWinWhileOneIsSaved) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	system->survey = {survey_record(0, 149, "", derived(3))};
	system->on_air = std::set{derived(3), other_};
	know_the_key_ = {derived(3), other_};
	system->manual = {"uci"};
	ASSERT_NO_FATAL_FAILURE(run_until_survey());
	for (const auto end = now + 60s; system->count("uci") == 0 && now < end;) run_answering(200ms);
	ASSERT_EQ(system->count("uci"), 1);
	EXPECT_TRUE(driver->uplink().configure(Band::ghz5, kBackhaul, {other_, 36}));
	system->manual.clear();
	system->end("uci", 0);
	run_answering(60s);
	EXPECT_EQ(configured(), (UplinkTarget{other_, 36}));
	EXPECT_TRUE(driver->uplink().associated());
}

TEST_F(ChangedAddress, ProofComesTooLateForNewerSettings) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	system->survey = {survey_record(0, 149, "", derived(1))};
	system->on_air = std::set{derived(1), other_};
	ASSERT_NO_FATAL_FAILURE(run_until_survey());
	run_answering(12s);
	ASSERT_EQ(tried().back(), derived(1).str());
	system->manual = {"uci"};
	EXPECT_TRUE(driver->uplink().configure(Band::ghz5, kBackhaul, {other_, 36}));
	know_the_key_ = {derived(1), other_};
	run_answering(4s);
	system->manual.clear();
	system->end("uci", 0);
	run_answering(30s);
	EXPECT_EQ(configured(), (UplinkTarget{other_, 36}));
}

TEST_F(ChangedAddress, SettingsChangedByOthersWin) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	system->survey = {survey_record(0, 149, "", derived(1)), survey_record(1, 149, "", derived(3))};
	ASSERT_NO_FATAL_FAILURE(run_until_survey());
	run_answering(15s);
	ASSERT_EQ(tried().back(), derived(1).str());
	auto& text = system->files["/etc/config/wireless"];
	const auto at = text.find(kAbove.str());
	ASSERT_NE(at, std::string::npos);
	text.replace(at, 17, other_.str());
	system->commands.clear();
	run_answering(60s);
	EXPECT_EQ(tried(), std::vector<std::string>{other_.str()});
}

TEST_F(ChangedAddress, CableEndsTheSearch) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	system->survey = {survey_record(0, 149, "", derived(1)), survey_record(1, 149, "", derived(3))};
	ASSERT_NO_FATAL_FAILURE(run_until_survey());
	run_answering(15s);
	ASSERT_EQ(tried().back(), derived(1).str());
	system->interfaces["lan1"].carrier = true;
	system->commands.clear();
	run_answering(60s);
	EXPECT_EQ(tried(), std::vector<std::string>{kAbove.str()});
}

TEST_F(ChangedAddress, FailedSavingReturnsToTheKnownOne) {
	ASSERT_NO_FATAL_FAILURE(lose_uplink());
	system->survey = {survey_record(0, 149, "", derived(3))};
	system->on_air = std::set{derived(3)};
	know_the_key_ = {derived(3)};
	system->uci_failures = 100;
	ASSERT_NO_FATAL_FAILURE(run_until_survey());
	run_answering(60s);
	EXPECT_EQ(system->count("uci"), 3);
	EXPECT_EQ(configured(), kTarget);
	EXPECT_EQ(tried().back(), kAbove.str());
}

TEST_F(MtWifi, UplinkLeavesTheBridge) {
	system->ports["apcli0"] = 3;  // left by a crash
	start();
	EXPECT_FALSE(system->ports.contains("apcli0"));
	auto& uplink = driver->uplink();
	ASSERT_NO_FATAL_FAILURE(connect_uplink());
	EXPECT_TRUE(uplink.set_bridged(true));
	run(400ms);
	auto changed = kBackhaul;
	changed.key = "anotherkey";
	EXPECT_TRUE(uplink.configure(Band::ghz5, changed, kTarget));  // before Wi-Fi restarts
	system->commands.clear();
	run(5s);
	const auto place = [&](const char* text) { return std::find(system->commands.begin(), system->commands.end(), text); };
	EXPECT_LT(place("bridge - apclix0"), place("wifi reload"));
	EXPECT_NE(place("wifi reload"), system->commands.end());
	EXPECT_TRUE(uplink.set_bridged(true));
	run(400ms);
	EXPECT_TRUE(uplink.bridged());
	uplink.disable();
	EXPECT_FALSE(uplink.bridged());
	run(5s);
	EXPECT_FALSE(uplink.associated());
}

TEST_F(MtWifi, RepeaterModeKeepsItsUplink) {
	auto& text = system->files["/etc/config/wireless"];
	text.replace(text.find("option disabled '1'"), 19, "option disabled '0'");
	system->ports["apclix0"] = 3;
	system->interfaces["apclix0"].carrier = true;
	start();
	run(1s);
	auto& uplink = driver->uplink();
	EXPECT_FALSE(uplink.configure(Band::ghz5, kBackhaul, kTarget));
	EXPECT_FALSE(uplink.associated());
	EXPECT_FALSE(uplink.set_bridged(true));
	uplink.disable();
	run(1s);
	EXPECT_TRUE(system->ports.contains("apclix0"));
	EXPECT_EQ(system->count("bridge"), 0);
	EXPECT_EQ(system->count("uci"), 0);
}

TEST_F(MtWifi, PortSettling) {
	start();
	EXPECT_FALSE(driver->uplink().port_settling());
	system->ports["lan1"] = 2;
	EXPECT_TRUE(driver->uplink().port_settling());
	system->interfaces["lan1"].carrier = false;
	EXPECT_FALSE(driver->uplink().port_settling());
	EXPECT_FALSE(driver->uplink().cable_connected());
}

TEST(Guard, Rules) {
	EXPECT_EQ(guard_rules(MacAddr{{2, 0, 0, 0, 0, 1}}, {MacAddr{{2, 0, 0, 0, 0, 9}}, MacAddr{{2, 0, 0, 0, 0, 10}}}, {"lan1", "eth1"}),
	          "add table bridge meshd_uplink\n"
	          "delete table bridge meshd_uplink\n"
	          "table bridge meshd_uplink {\n"
	          "\tcounter loop { }\n"
	          "\tchain pre {\n"
	          "\t\ttype filter hook prerouting priority -300; policy accept;\n"
	          "\t\tiifname { \"apcli0\", \"apclix0\" } ether saddr 02:00:00:00:00:01 drop\n"
	          "\t\tether saddr 02:00:00:00:00:01 counter name loop drop\n"
	          "\t\tiifname { \"eth1\", \"lan1\" } ether saddr { 02:00:00:00:00:09, 02:00:00:00:00:0a } counter name loop drop\n"
	          "\t}\n}\n");
	EXPECT_EQ(counter_packets(R"({"counter": {"packets": 12, "bytes": 5}})"), 12U);
	EXPECT_EQ(counter_packets(R"({"packets":7})"), 7U);
	EXPECT_FALSE(counter_packets(R"({"packets": )"));
	EXPECT_FALSE(counter_packets(""));
	EXPECT_EQ(probe_address(MacAddr{{0, 0, 0, 0, 254, 255}}), "169.254.1.2");
}

TEST(Profiles, FollowTheChip) {
	const auto directory = std::filesystem::temp_directory_path() / ("meshd-profiles-" + std::to_string(std::random_device{}()));
	std::filesystem::create_directory(directory);
	const auto names = [&] {
		std::vector<std::string> out;
		for (const auto& path : find_wifi_profiles(directory.string())) out.push_back(std::filesystem::path{path}.filename().string());
		return out;
	};
	EXPECT_EQ(names(), (std::vector<std::string>{"mt7981.dbdc.b0.dat", "mt7981.dbdc.b1.dat"}));
	std::ofstream{directory / "mt7986-ax6000.dbdc.b0.dat"} << "Default\n";
	EXPECT_EQ(names(), (std::vector<std::string>{"mt7986-ax6000.dbdc.b0.dat", "mt7986-ax6000.dbdc.b1.dat"}));
	std::filesystem::remove_all(directory);
}

}  // namespace
}  // namespace mesh::mtwifi

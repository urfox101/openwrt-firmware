#include <gtest/gtest.h>

#include <algorithm>

#include "platform/config.hpp"

using namespace mesh;
using namespace mesh::platform;
using namespace std::chrono_literals;

namespace {

MacAddr mac(const char* text) { return *MacAddr::parse(text); }

const std::string kWireless{
    "config wifi-device 'MT7981_1_1'\n\toption band '2g'\n"
    "config wifi-device 'MT7981_1_2'\n\toption band '5g'\n"
    "config wifi-iface 'default_MT7981_1_1'\n\toption device 'MT7981_1_1'\n\toption network 'lan'\n\toption mode 'ap'\n"
    "\toption ssid 'Home'\n\toption encryption 'psk2+ccmp'\n\toption key 'secret-one'\n"
    "config wifi-iface 'default_MT7981_1_2'\n\toption device 'MT7981_1_2'\n\toption network 'lan'\n\toption mode 'ap'\n"
    "\toption ssid 'Home'\n\toption encryption 'sae-mixed'\n\toption key 'secret-one'\n"
    "config wifi-iface 'guest_MT7981_1_1'\n\toption device 'MT7981_1_1'\n\toption network 'guest'\n\toption mode 'ap'\n"
    "\toption ssid 'Guest'\n\toption encryption 'psk2'\n\toption key 'guest-key'\n"
    "config wifi-iface 'meshd_MT7981_1_1_1'\n\toption device 'MT7981_1_1'\n\toption network 'lan'\n\toption mode 'ap'\n"
    "\toption ssid 'Extra'\n\toption encryption 'psk2'\n\toption key 'extra-key'\n"};

UciPackage wireless(const std::string& more = {}) { return *parse_uci(kWireless + more); }

}  // namespace

TEST(Config, DefaultsAreOff) {
	const auto result = read_config({});
	EXPECT_EQ(result.config, Config{});
	EXPECT_FALSE(result.config.enabled);
	EXPECT_FALSE(result.config.uplink);
	EXPECT_TRUE(result.config.uplink_on_demand);
	EXPECT_FALSE(result.config.steering.enabled);
	EXPECT_TRUE(result.problems.empty());
}

TEST(Config, ReadsEverything) {
	const auto package = parse_uci(
	    "config meshd 'main'\n\toption enabled '1'\n\toption role 'controller'\n\tlist approved '02:00:00:00:00:01'\n\tlist approved '02:00:00:00:00:01'\n"
	    "\tlist approved 'junk'\n\toption controller '02:00:00:00:00:09'\n\toption al_mac '02:aa:00:00:00:09'\n\toption wpa3 '0'\n"
	    "config uplink 'uplink'\n\toption enabled '1'\n\toption band '2g'\n\toption on_demand '0'\n"
	    "config steering 'steering'\n\toption enabled '1'\n\toption dry_run '0'\n\toption weak_dbm '-70'\n\toption weak_for '15'\n"
	    "config network\n\toption ssid 'Net'\n\toption encryption 'sae'\n\toption key 'password'\n\toption backhaul '1'\n"
	    "config network\n\toption ssid 'Open'\n");
	const auto [config, problems] = read_config(*package);
	EXPECT_TRUE(config.enabled);
	EXPECT_EQ(config.role, Role::controller);
	EXPECT_EQ(config.approved, std::vector{mac("02:00:00:00:00:01")});
	EXPECT_EQ(config.controller, mac("02:00:00:00:00:09"));
	EXPECT_EQ(config.al_mac, mac("02:aa:00:00:00:09"));
	EXPECT_FALSE(config.wpa3);
	EXPECT_TRUE(config.uplink);
	EXPECT_EQ(config.uplink_band, Band::ghz2);
	EXPECT_FALSE(config.uplink_on_demand);
	EXPECT_EQ(config.steering.weak_dbm, -70);
	EXPECT_EQ(config.steering.weak_for, 15s);
	EXPECT_FALSE(config.steering.dry_run);
	ASSERT_EQ(config.networks.size(), 1U);
	EXPECT_EQ(config.networks[0], (BssConfig{"Net", Security::wpa3, "password", true, true}));
	EXPECT_EQ(problems.size(), 2U);
	EXPECT_TRUE(read_config(*parse_uci("config network\n\toption ssid 'N'\n\toption encryption 'psk2'\n\toption key 'password'\n\toption fronthaul '0'\n"))
	                .config.networks.empty());
}

TEST(Config, SteeringOutOfRangeIsNotUsed) {
	const auto result = read_config(*parse_uci("config steering 'steering'\n\toption enabled '1'\n\toption weak_dbm '-10'\n"));
	EXPECT_FALSE(result.config.steering.enabled);
	EXPECT_EQ(result.problems.size(), 1U);
}

TEST(Config, AutomaticRole) {
	Config config;
	EXPECT_FALSE(config.acts_as_controller());
	config.approved = {mac("02:00:00:00:00:01")};
	EXPECT_TRUE(config.acts_as_controller());
	config.controller = mac("02:00:00:00:00:02");
	EXPECT_FALSE(config.acts_as_controller());
	config.role = Role::controller;
	EXPECT_TRUE(config.acts_as_controller());
}

TEST(Config, SavesOnlyWhatChanged) {
	Config before;
	EXPECT_EQ(save_commands(before, before), "");
	Config after{before};
	after.approved = {mac("02:00:00:00:00:01"), mac("02:00:00:00:00:02")};
	EXPECT_EQ(save_commands(before, after),
	          "set meshd.main='meshd'\nadd_list meshd.main.approved='02:00:00:00:00:01'\nadd_list meshd.main.approved='02:00:00:00:00:02'\ncommit meshd\n");
	EXPECT_EQ(save_commands(after, before), "set meshd.main='meshd'\ndelete meshd.main.approved\ncommit meshd\n");
	after = before;
	after.controller = mac("02:00:00:00:00:03");
	EXPECT_EQ(save_commands(before, after), "set meshd.main='meshd'\nset meshd.main.controller='02:00:00:00:00:03'\ncommit meshd\n");
	EXPECT_EQ(save_commands(after, before), "set meshd.main='meshd'\ndelete meshd.main.controller\ncommit meshd\n");
	after = before;
	after.steering.weak_dbm = -80;
	EXPECT_NE(save_commands(before, after).find("set meshd.steering.weak_dbm='-80'\n"), std::string::npos);
}

TEST(Config, AlMac) {
	const auto a = derive_al_mac(mac("40:e1:e4:12:34:56"));
	EXPECT_EQ(a, derive_al_mac(mac("40:e1:e4:12:34:56")));
	EXPECT_NE(a, derive_al_mac(mac("40:e1:e4:12:34:57")));
	EXPECT_EQ(a.octets[0] & 3U, 2U);
	EXPECT_NE(a.octets[1], 0xE1);
	EXPECT_FALSE(derive_al_mac(mac("ff:ff:ff:ff:ff:ff")).is_multicast());
}

TEST(LocalNetworks, OnlyTheOrdinaryLanNetworks) {
	const auto local =
	    read_local_networks(wireless("config wifi-iface 'guest5'\n\toption device 'MT7981_1_2'\n\toption network 'lan'\n\toption mode 'ap'\n"
	                                 "\toption ssid 'Visitors'\n\toption encryption 'psk2'\n\toption key 'guest-key'\n"));
	ASSERT_EQ(local.networks.size(), 2U);
	EXPECT_EQ(local.networks[0].device, "MT7981_1_1");
	EXPECT_EQ(local.networks[0].bss, (BssConfig{"Home", Security::wpa2, "secret-one", true, false}));
	EXPECT_EQ(local.networks[1].bss.security, Security::wpa2_wpa3);
}

TEST(LocalNetworks, ShareWithTheOwnBackhaul) {
	const BssConfig own{"mesh-123456", Security::wpa2, "a long random key", false, true};
	auto local = read_local_networks(wireless());
	Config config;
	const std::vector<BssConfig> plain{local.networks[0].bss};
	EXPECT_EQ(networks_to_share(config, local, own), plain) << "not switched on";
	config.uplink = true;
	EXPECT_EQ(networks_to_share(config, local, std::nullopt), plain);
	EXPECT_EQ(networks_to_share(config, local, own), (std::vector{plain[0], own}));
	EXPECT_TRUE(networks_to_share(config, {}, own).empty());
	// A new password of the main network does not touch the one for uplinks.
	for (auto& network : local.networks) network.bss.key = "another key";
	const auto changed = networks_to_share(config, local, own);
	ASSERT_EQ(changed.size(), 2U);
	EXPECT_EQ(changed[0].key, "another key");
	EXPECT_EQ(changed[1], own);

	config.networks = {{"Net", Security::wpa2, "password", true, true}, {"Back", Security::wpa2, "password", false, true}};
	EXPECT_EQ(networks_to_share(config, local, own), (std::vector{BssConfig{"Net", Security::wpa2, "password", true, false}, own}));
}

TEST(LocalNetworks, DisabledAndUnsupported) {
	const std::string changed{
	    "config wifi-iface 'default_MT7981_1_1'\n\toption disabled '1'\n"
	    "config wifi-iface 'default_MT7981_1_2'\n\toption encryption 'none'\n"};
	const auto local = read_local_networks(wireless(changed));
	EXPECT_TRUE(local.networks.empty());
	ASSERT_EQ(local.problems.size(), 1U);
	EXPECT_EQ(local.problems[0].find("secret"), std::string::npos);
	EXPECT_TRUE(
	    read_local_networks(wireless("config wifi-device 'MT7981_1_1'\n\toption disabled '1'\nconfig wifi-device 'MT7981_1_2'\n\toption disabled '1'\n"))
	        .networks.empty());
}

TEST(LocalNetworks, BadKeyIsAProblem) {
	for (const std::string key : {"short", "", "tab\there-long", "not-ascii-\xC3\xA9"}) {
		const auto local = read_local_networks(wireless("config wifi-iface 'default_MT7981_1_1'\n\toption key '" + key + "'\n"));
		EXPECT_EQ(local.networks.size(), 1U);
		EXPECT_EQ(local.problems.size(), 1U);
	}
}

TEST(LocalNetworks, SecurityNames) {
	EXPECT_EQ(security_from_uci("psk2"), Security::wpa2);
	EXPECT_EQ(security_from_uci("psk2+ccmp"), Security::wpa2);
	EXPECT_EQ(security_from_uci("sae"), Security::wpa3);
	EXPECT_EQ(security_from_uci("sae-mixed"), Security::wpa2_wpa3);
	for (const auto* other : {"none", "psk", "psk-mixed", "owe", "wpa2", "wep", "", "sae-ext"}) EXPECT_FALSE(security_from_uci(other)) << other;
}

TEST(LocalNetworks, RepeaterAndSavedUplink) {
	EXPECT_FALSE(repeater_active(wireless()));
	EXPECT_TRUE(repeater_active(wireless("config wifi-iface 'repeater'\n\toption mode 'sta'\n")));
	EXPECT_FALSE(repeater_active(wireless("config wifi-iface 'repeater'\n\toption mode 'sta'\n\toption disabled '1'\n")));

	const std::string uplink{
	    "config wifi-iface 'meshd_uplink'\n\toption mode 'sta'\n\toption device 'MT7981_1_2'\n\toption ssid 'Back'\n\toption encryption 'psk2'\n\toption key "
	    "'back-key'\n"};
	const std::string target{"5g 02:00:00:00:00:07 36\n"};
	EXPECT_FALSE(has_uplink_section(wireless()));
	EXPECT_TRUE(has_uplink_section(wireless(uplink)));
	EXPECT_FALSE(read_saved_uplink(wireless(), target));
	EXPECT_FALSE(read_saved_uplink(wireless(uplink), "")) << "no target, no uplink";
	EXPECT_FALSE(read_saved_uplink(wireless(uplink), "2g 02:00:00:00:00:07 6\n"));
	const auto saved = read_saved_uplink(wireless(uplink), target);
	ASSERT_TRUE(saved);
	EXPECT_EQ(saved->band, Band::ghz5);
	EXPECT_EQ(saved->backhaul, (BssConfig{"Back", Security::wpa2, "back-key", false, true}));
	EXPECT_EQ(saved->target, (UplinkTarget{mac("02:00:00:00:00:07"), 36}));
	EXPECT_FALSE(read_saved_uplink(wireless(uplink + "\toption disabled '1'\n"), target));
}

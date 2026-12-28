#include <gtest/gtest.h>

#include "fake_uci.hpp"
#include "sample_config.hpp"

namespace mesh::mtwifi {
namespace {

using namespace mesh::test;

const BssConfig kHome{"Home", Security::wpa2, "password1", true, false};
const MacAddr kPhoneMac{{2, 0, 0, 0, 0, 0x77}};
const BssConfig kBackhaul{"mesh-back", Security::wpa2, "backhaulkey", false, true};

WirelessConfig sample(const std::string& more = {}) { return *WirelessConfig::parse(kWireless + more); }
WirelessConfig after(const WirelessConfig& config, const Plan& plan) { return *WirelessConfig::parse(run_uci(to_text(config.sections()), plan.commands)); }

TEST(UciText, AllWaysOfQuoting) {
	const auto config = WirelessConfig::parse(
	    "package wireless\n# comment 'with quote\nconfig a \"one\"\n\toption x 'it'\\''s # no comment' # comment\n"
	    "\toption y \"a\\\"b\\\\c\"\n\toption z plain\\ text\n\tlist l 1\n\tlist l '2 3'\n\toption n 'two\nlines'\nconfig b\nconfig b;option q w\r\n");
	ASSERT_TRUE(config);
	ASSERT_EQ(config->sections().size(), 3U);
	const auto& one = config->sections()[0];
	EXPECT_EQ(one.id, "one");
	EXPECT_EQ(one.get("x"), "it's # no comment");
	EXPECT_EQ(one.get("y"), "a\"b\\c");
	EXPECT_EQ(one.get("z"), "plain text");
	EXPECT_EQ(*one.find("l"), (std::vector<std::string>{"1", "2 3"}));
	EXPECT_EQ(one.get("n"), "two\nlines");
	EXPECT_EQ(config->sections()[2].id, "@b[1]");
	EXPECT_EQ(config->sections()[2].get("q"), "w");
}

TEST(UciText, DamagedFilesAreRefused) {
	EXPECT_FALSE(WirelessConfig::parse("config a 'open"));
	EXPECT_FALSE(WirelessConfig::parse("option x 1\n"));
	EXPECT_FALSE(WirelessConfig::parse("config a b\noption x\n"));
	EXPECT_FALSE(WirelessConfig::parse("config a b\nconfig a b\n"));
	EXPECT_FALSE(WirelessConfig::parse(std::string("config a b\0", 11)));
	EXPECT_TRUE(WirelessConfig::parse(""));
}

TEST(Config, AccessPoints) {
	const auto config = sample(
	    "config wifi-iface 'extra'\noption device MT7981_1_1\noption network 'lan'\noption mode ap\noption ssid x\noption key 12345678\noption multi_ap 1\n");
	const auto points = config.access_points();
	ASSERT_EQ(points.size(), 3U);
	EXPECT_EQ(points[0].interface, "ra0");
	EXPECT_TRUE(points[0].main);
	EXPECT_EQ(points[0].config, kHome);
	EXPECT_EQ(points[1].interface, "ra2");  // the guest network is ra1
	EXPECT_TRUE(points[1].config.backhaul);
	EXPECT_FALSE(points[1].config.fronthaul);
	EXPECT_EQ(points[2].interface, "rax0");
	EXPECT_FALSE(config.repeater_enabled());
	EXPECT_FALSE(config.uplink());
}

TEST(Plan, EqualSettingsChangeNothing) {
	const auto plan = plan_networks(sample(), {{kRadio2, {kHome}}, {kRadio5, {kHome}}});
	EXPECT_EQ(plan.commands, "");
	EXPECT_FALSE(plan.reload);
	EXPECT_EQ(plan.error, "");
}

TEST(Plan, ChangedKeyOnly) {
	auto network = kHome;
	network.key = "it's new; $(x) \\";
	const auto plan = plan_networks(sample(), {{kRadio2, {network}}, {kRadio5, {kHome}}});
	EXPECT_EQ(plan.commands, "set wireless.default_MT7981_1_1.key='it'\\''s new; $(x) \\'\ncommit wireless\n");
	EXPECT_TRUE(plan.reload);
	EXPECT_EQ(after(sample(), plan).access_points()[0].config, network);
}

TEST(Plan, ExtraBackhaulNetwork) {
	const auto plan = plan_networks(sample(), {{kRadio5, {kBackhaul, kHome}}});
	EXPECT_EQ(plan.commands,
	          "set wireless.meshd_MT7981_1_2_1=wifi-iface\n"
	          "set wireless.meshd_MT7981_1_2_1.device='MT7981_1_2'\n"
	          "set wireless.meshd_MT7981_1_2_1.mode='ap'\n"
	          "set wireless.meshd_MT7981_1_2_1.network='lan'\n"
	          "set wireless.meshd_MT7981_1_2_1.ssid='mesh-back'\n"
	          "set wireless.meshd_MT7981_1_2_1.encryption='psk2'\n"
	          "set wireless.meshd_MT7981_1_2_1.key='backhaulkey'\n"
	          "set wireless.meshd_MT7981_1_2_1.hidden='1'\n"
	          "set wireless.meshd_MT7981_1_2_1.isolate='0'\n"
	          "set wireless.meshd_MT7981_1_2_1.multi_ap='1'\n"
	          "set wireless.meshd_MT7981_1_2_1.disabled='0'\n"
	          "commit wireless\n");
	const auto config = after(sample(), plan);
	EXPECT_EQ(config.access_points().back().config, kBackhaul);
	EXPECT_EQ(config.access_points().back().interface, "rax1");
	EXPECT_EQ(plan_networks(config, {{kRadio5, {kHome, kBackhaul}}}).commands, "");
	// An empty list switches only that one off, and it comes back in the same place.
	const auto off = plan_networks(config, {{kRadio5, {}}});
	EXPECT_EQ(off.commands, "set wireless.meshd_MT7981_1_2_1.disabled='1'\ncommit wireless\n");
	EXPECT_EQ(plan_networks(after(config, off), {{kRadio5, {kHome, kBackhaul}}}).commands, "set wireless.meshd_MT7981_1_2_1.disabled='0'\ncommit wireless\n");
}

TEST(Plan, SharedNetworkOnlyNotesTheRole) {
	auto both = kHome;
	both.backhaul = true;
	const auto plan = plan_networks(sample(), {{kRadio5, {both}}});
	EXPECT_EQ(plan.commands, "set wireless.default_MT7981_1_2.multi_ap='3'\ncommit wireless\n");
	EXPECT_FALSE(plan.reload);  // the driver takes the role while it runs
	EXPECT_EQ(after(sample(), plan).access_points()[1].config, both);
}

TEST(Plan, GuestNetworkIsNeverTouched) {
	const auto before = sample();
	auto network = kHome;
	network.ssid = "New";
	const auto plan = plan_networks(before, {{kRadio2, {network, kBackhaul}}, {kRadio5, {}}});
	EXPECT_EQ(plan.commands.find("guest"), std::string::npos);
	const auto result = after(before, plan);
	EXPECT_EQ(result.section("guest_MT7981_1_1")->options, before.section("guest_MT7981_1_1")->options);
	EXPECT_EQ(result.section("default_MT7981_1_1")->get("macfilter"), "deny");
}

TEST(Plan, InvalidSetsChangeNothingAtAll) {
	auto bad = [](auto change) {
		auto network = kHome;
		change(network);
		return plan_networks(sample(), {{kRadio2, {kBackhaul, kHome}}, {kRadio5, {network}}});
	};
	const std::vector<Plan> plans{
	    bad([](auto& network) { network.ssid = "a\nb"; }),
	    bad([](auto& network) { network.ssid = std::string("a\0b", 3); }),
	    bad([](auto& network) { network.ssid.clear(); }),
	    bad([](auto& network) { network.ssid = std::string(33, 'x'); }),
	    bad([](auto& network) { network.key = "short"; }),
	    bad([](auto& network) { network.key = "line\nbreak12"; }),
	    bad([](auto& network) { network.key = std::string(64, 'g'); }),
	    bad([](auto& network) { network.fronthaul = false; }),
	    plan_networks(sample(), {{kRadio2, {kHome, kHome, kHome, kHome, kHome}}}),
	    plan_networks(sample(), {{"x'\n", {kHome}}}),
	};
	for (const auto& plan : plans) {
		EXPECT_EQ(plan.commands, "");
		EXPECT_FALSE(plan.reload);
		EXPECT_NE(plan.error, "");
	}
}

TEST(Plan, OddCharacters) {
	auto network = kHome;
	network.ssid = "\xE5\xAE\xB6 \"'`$;#\\\xFF";
	const auto plan = plan_networks(sample(), {{kRadio2, {network}}});
	EXPECT_EQ(plan.commands, "set wireless.default_MT7981_1_1.ssid='\xE5\xAE\xB6 \"'\\''`$;#\\\xFF'\ncommit wireless\n");
	const auto config = after(sample(), plan);
	EXPECT_EQ(config.access_points()[0].config, network);
	EXPECT_EQ(plan_networks(config, {{kRadio2, {network}}}).commands, "");
}

TEST(Plan, AnInterruptedChangeIsCompleted) {
	auto network = kHome;
	network.ssid = "New";
	const std::map<std::string, std::vector<BssConfig>> wanted{{kRadio2, {network, kBackhaul}}, {kRadio5, {network, kBackhaul}}};
	const auto full = plan_networks(sample(), wanted);
	const auto lines = static_cast<std::size_t>(std::count(full.commands.begin(), full.commands.end(), '\n'));
	for (std::size_t limit{0}; limit < lines; ++limit) {
		const auto partial = *WirelessConfig::parse(run_uci(to_text(sample().sections()), full.commands, limit));
		const auto rest = plan_networks(partial, wanted);
		EXPECT_EQ(rest.error, "");
		const auto result = after(partial, rest);
		EXPECT_EQ(plan_networks(result, wanted).commands, "") << limit;
		EXPECT_EQ(result.access_points().size(), 4U);
	}
}

TEST(Plan, Uplink) {
	const auto plan = plan_uplink(sample(), UplinkWish{Band::ghz5, kBackhaul, kTarget});
	EXPECT_EQ(plan.commands,
	          "set wireless.meshd_uplink=wifi-iface\n"
	          "set wireless.meshd_uplink.device='MT7981_1_2'\n"
	          "set wireless.meshd_uplink.meshd_channel='44 36'\n"
	          "set wireless.MT7981_1_2.channel='44'\n"
	          "set wireless.meshd_uplink.mode='sta'\n"
	          "set wireless.meshd_uplink.bssid='02:ab:00:00:00:01'\n"
	          "set wireless.meshd_uplink.ssid='mesh-back'\n"
	          "set wireless.meshd_uplink.encryption='psk2'\n"
	          "set wireless.meshd_uplink.key='backhaulkey'\n"
	          "set wireless.meshd_uplink.disabled='0'\n"
	          "reorder wireless.meshd_uplink=5\n"  // in front of the one of the repeater mode
	          "commit wireless\n");
	const auto config = after(sample(), plan);
	EXPECT_EQ(config.uplink()->band, Band::ghz5);
	EXPECT_EQ(plan_uplink(config, UplinkWish{Band::ghz5, kBackhaul, kTarget}).commands, "");
	EXPECT_EQ(plan_uplink(config, std::nullopt).commands,
	          "set wireless.MT7981_1_2.channel='36'\n"
	          "delete wireless.meshd_uplink\n"
	          "commit wireless\n");
	EXPECT_EQ(plan_uplink(sample(), std::nullopt).commands, "");
	EXPECT_EQ(config.uplink()->target, kTarget);
	EXPECT_NE(plan_uplink(sample(), UplinkWish{Band::ghz5, kBackhaul, {MacAddr{}, 44}}).error, "");
	EXPECT_FALSE(sample("config wifi-iface 'meshd_uplink'\noption device MT7981_1_2\noption mode sta\n").uplink());  // not bound to one
	// The other radio has no such section, so nothing is moved.
	EXPECT_EQ(plan_uplink(sample(), UplinkWish{Band::ghz2, kBackhaul, {kAbove, 6}}).commands.find("reorder"), std::string::npos);
}

TEST(Plan, UplinkFollowsWithoutARestart) {
	auto config = after(sample(), plan_uplink(sample(), UplinkWish{Band::ghz5, kBackhaul, kTarget}));
	const auto channel = plan_uplink(config, UplinkWish{Band::ghz5, kBackhaul, {kAbove, 149}});
	EXPECT_EQ(channel.commands, "set wireless.meshd_uplink.meshd_channel='149 36'\nset wireless.MT7981_1_2.channel='149'\ncommit wireless\n");
	EXPECT_FALSE(channel.reload);
	config = after(config, channel);
	const auto peer = plan_uplink(config, UplinkWish{Band::ghz5, kBackhaul, {kPhoneMac, 149}});
	EXPECT_EQ(peer.commands, "set wireless.meshd_uplink.bssid='02:00:00:00:00:77'\ncommit wireless\n");
	EXPECT_FALSE(peer.reload);
	// Networks for phones leave the channel alone.
	auto network = kHome;
	network.ssid = "New";
	EXPECT_EQ(plan_networks(config, {{kRadio5, {network, kBackhaul}}}).commands.find("channel"), std::string::npos);
	EXPECT_EQ(after(config, plan_uplink(config, std::nullopt)).section(kRadio5)->get("channel"), "36");
}

TEST(Plan, EarlierChannelComesBack) {
	const auto channel = [](const WirelessConfig& config, const char* radio) { return config.section(radio)->get("channel"); };
	const auto on2 = after(sample(), plan_uplink(sample(), UplinkWish{Band::ghz2, kBackhaul, {kAbove, 11}}));
	EXPECT_EQ(channel(on2, kRadio2), "11");
	EXPECT_EQ(channel(after(on2, plan_uplink(on2, std::nullopt)), kRadio2), "auto");
	EXPECT_EQ(channel(after(on2, plan_restore(on2, sample())), kRadio2), "auto");

	// The uplink moves to the other band.
	const auto on5 = after(on2, plan_uplink(on2, UplinkWish{Band::ghz5, kBackhaul, kTarget}));
	EXPECT_EQ(channel(on5, kRadio2), "auto");
	EXPECT_EQ(channel(on5, kRadio5), "44");
	EXPECT_EQ(plan_uplink(on5, UplinkWish{Band::ghz5, kBackhaul, kTarget}).commands, "");
	EXPECT_EQ(channel(after(on5, plan_uplink(on5, std::nullopt)), kRadio5), "36");

	// What the user has set meanwhile is newer than our note.
	const auto edited = *WirelessConfig::parse(run_uci(to_text(on5.sections()), "set wireless.MT7981_1_2.channel='157'\n"));
	EXPECT_EQ(channel(after(edited, plan_uplink(edited, std::nullopt)), kRadio5), "157");
	const auto again = after(edited, plan_uplink(edited, UplinkWish{Band::ghz5, kBackhaul, kTarget}));
	EXPECT_EQ(channel(again, kRadio5), "44");
	EXPECT_EQ(channel(after(again, plan_uplink(again, std::nullopt)), kRadio5), "157");

	// There was none at all.
	const auto bare = *WirelessConfig::parse(run_uci(to_text(sample().sections()), "delete wireless.MT7981_1_2.channel\n"));
	const auto on = after(bare, plan_uplink(bare, UplinkWish{Band::ghz5, kBackhaul, kTarget}));
	EXPECT_EQ(after(on, plan_uplink(on, std::nullopt)).section(kRadio5)->find("channel"), nullptr);
}

TEST(Plan, UplinkChannels) {
	for (const int channel : {36, 48, 149, 165}) EXPECT_TRUE(usable_uplink_channel(Band::ghz5, static_cast<std::uint8_t>(channel))) << channel;
	for (const int channel : {0, 6, 37, 52, 64, 100, 144, 255}) {
		EXPECT_FALSE(usable_uplink_channel(Band::ghz5, static_cast<std::uint8_t>(channel))) << channel;
		const auto plan = plan_uplink(sample(), UplinkWish{Band::ghz5, kBackhaul, {kAbove, static_cast<std::uint8_t>(channel)}});
		EXPECT_EQ(plan.commands, "");
		EXPECT_NE(plan.error, "");
	}
	EXPECT_TRUE(usable_uplink_channel(Band::ghz2, 13));
	EXPECT_FALSE(usable_uplink_channel(Band::ghz2, 36));
}

TEST(Plan, UplinkIsRefusedInRepeaterMode) {
	std::string text{kWireless};
	text.replace(text.find("option disabled '1'"), 19, "option disabled '0'");
	const auto config = *WirelessConfig::parse(text);
	EXPECT_TRUE(config.repeater_enabled());
	const auto plan = plan_uplink(config, UplinkWish{Band::ghz5, kBackhaul, kTarget});
	EXPECT_EQ(plan.commands, "");
	EXPECT_NE(plan.error, "");
}

TEST(Plan, RestorePutsEverythingBack) {
	auto network = kHome;
	network.ssid = "New";
	network.security = Security::wpa3;
	auto config = after(sample(), plan_networks(sample(), {{kRadio2, {network, kBackhaul}}, {kRadio5, {network}}}));
	config = after(config, plan_uplink(config, UplinkWish{Band::ghz5, kBackhaul, kTarget}));
	const auto plan = plan_restore(config, sample());
	EXPECT_TRUE(plan.reload);
	const auto result = after(config, plan);
	EXPECT_EQ(result.section(kUplinkSection), nullptr);
	EXPECT_EQ(result.sections().size(), sample().sections().size());
	EXPECT_EQ(result.section("default_MT7981_1_1")->get("encryption"), "psk2+ccmp");
	EXPECT_EQ(result.access_points()[0].config, kHome);
	EXPECT_EQ(plan_restore(result, sample()).commands, "");
}

TEST(Plan, BackhaulNetworkAloneLeavesTheMainOneAlone) {
	const auto plan = plan_networks(sample(), {{kRadio5, {kBackhaul}}});
	EXPECT_EQ(plan.error, "");
	EXPECT_FALSE(plan.changes_main);
	EXPECT_EQ(plan.commands.find("default_"), std::string::npos);
	const auto config = after(sample(), plan);
	EXPECT_EQ(config.sections().back().id, "meshd_MT7981_1_2_1");  // last: the others keep their interfaces
	const auto points = config.access_points();
	ASSERT_EQ(points.size(), 3U);
	EXPECT_EQ(points[1].config, kHome);
	EXPECT_EQ(points[2].interface, "rax1");
	EXPECT_EQ(points[2].config, kBackhaul);
	EXPECT_EQ(plan_networks(config, {{kRadio5, {kBackhaul}}}).commands, "");
	// The role that the main network had with an earlier version is taken back.
	auto both = kHome;
	both.backhaul = true;
	const auto shared = after(sample(), plan_networks(sample(), {{kRadio5, {both}}}));
	EXPECT_EQ(after(shared, plan_networks(shared, {{kRadio5, {kBackhaul}}})).access_points()[1].config, kHome);
	// Without earlier settings a restore removes what is ours, and nothing else.
	const auto uplink = after(config, plan_uplink(config, UplinkWish{Band::ghz2, kBackhaul, {kAbove, 11}}));
	EXPECT_EQ(to_text(after(uplink, plan_restore(uplink, std::nullopt)).sections()), to_text(sample().sections()));
	EXPECT_EQ(plan_restore(sample(), std::nullopt).commands, "");
}

TEST(Plan, OnlyMainNetworksCountAsChanged) {
	auto network = kHome;
	EXPECT_FALSE(plan_networks(sample(), {{kRadio5, {network, kBackhaul}}}).changes_main);
	network.backhaul = true;
	EXPECT_FALSE(plan_networks(sample(), {{kRadio5, {network}}}).changes_main);
	network.ssid = "New";
	EXPECT_TRUE(plan_networks(sample(), {{kRadio2, {kHome}}, {kRadio5, {network}}}).changes_main);
}

TEST(Plan, MainNetworkIsTheOneInUse) {
	const auto unused = sample(
	    "config wifi-iface 'second'\noption device MT7981_1_2\noption network lan\noption mode ap\noption ssid Second\n"
	    "option encryption psk2\noption key 12345678\n");
	EXPECT_EQ(unused.main_section(kRadio5)->id, "default_MT7981_1_2");
	const auto config = *WirelessConfig::parse(run_uci(to_text(unused.sections()), "set wireless.default_MT7981_1_2.disabled='1'\n"));
	EXPECT_EQ(config.main_section(kRadio5)->id, "second");
	auto network = kHome;
	network.ssid = "New";
	const auto plan = plan_networks(config, {{kRadio5, {network}}});
	EXPECT_EQ(plan.commands.find("default_"), std::string::npos);
	EXPECT_TRUE(after(config, plan).access_points()[1].main);
	const auto all_off = *WirelessConfig::parse(run_uci(to_text(config.sections()), "set wireless.second.disabled='1'\n"));
	EXPECT_EQ(all_off.main_section(kRadio5)->id, "default_MT7981_1_2");
}

TEST(Plan, SwitchedOffUplinkDoesNotStandInTheWay) {
	const auto config = after(sample(), plan_uplink(sample(), UplinkWish{Band::ghz5, kBackhaul, kTarget}));
	const auto off = plan_uplink(config, std::nullopt);
	EXPECT_TRUE(off.reload);
	EXPECT_EQ(after(config, off).section(kUplinkSection), nullptr);
	EXPECT_EQ(after(config, off).section(kRadio5)->get("channel"), "36");
	// One that an earlier version left there switched off, in front of the repeater mode.
	const auto old = *WirelessConfig::parse(run_uci(to_text(config.sections()), "set wireless.meshd_uplink.disabled='1'\n"));
	EXPECT_EQ(after(old, plan_uplink(old, std::nullopt)).section(kUplinkSection), nullptr);
	EXPECT_FALSE(plan_uplink(old, std::nullopt).commands.empty());
	const auto repeater =
	    *WirelessConfig::parse(run_uci(to_text(old.sections()), "set wireless.repeater.disabled='0'\nset wireless.MT7981_1_2.channel='40'\n"));
	const auto plan = plan_uplink(repeater, std::nullopt);
	EXPECT_EQ(plan.commands, "delete wireless.meshd_uplink\ncommit wireless\n");
	EXPECT_TRUE(plan.reload);
}

TEST(Plan, UplinkNeedsWpa2) {
	auto network = kBackhaul;
	network.security = Security::wpa3;
	const auto plan = plan_uplink(sample(), UplinkWish{Band::ghz5, network, kTarget});
	EXPECT_EQ(plan.commands, "");
	EXPECT_NE(plan.error.find("WPA2"), std::string::npos);
	network.security = Security::wpa2_wpa3;
	EXPECT_NE(plan_uplink(sample(), UplinkWish{Band::ghz5, network, kTarget}).commands.find("encryption='psk2'"), std::string::npos);
}

TEST(Profile, Value) {
	EXPECT_EQ(profile_value("#x\nMapModeX=1\nMapMode=3\r\nMapMode=0\n", "MapMode"), "3");
	EXPECT_EQ(profile_value("MapMode=", "MapMode"), "");
	EXPECT_FALSE(profile_value("XMapMode=3\n", "MapMode"));
}

}  // namespace
}  // namespace mesh::mtwifi

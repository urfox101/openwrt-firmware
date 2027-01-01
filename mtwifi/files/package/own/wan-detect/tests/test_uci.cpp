#include <gtest/gtest.h>

#include "uci.hpp"

namespace wandetect {
namespace {

using Strings = std::vector<std::string>;

// As printed by `uci show` on an EA0326GMP, with settings that must survive.
constexpr std::string_view kNetwork{R"(network.loopback=interface
network.loopback.device='lo'
network.@device[0]=device
network.@device[0].name='br-lan'
network.@device[0].type='bridge'
network.@device[0].ports='lan1' 'lan2' 'lan3'
network.@device[0].stp='1'
network.lan=interface
network.lan.device='br-lan'
network.lan.proto='static'
network.lan.ipaddr='192.168.1.1/24'
network.wan=interface
network.wan.device='eth1'
network.wan.proto='pppoe'
network.wan.username='user@hinet.net'
network.wan.password='it'\''s a = "secret"
of two lines'
network.wan.dns='1.1.1.1' '8.8.8.8'
network.wan6=interface
network.wan6.device='eth1'
network.wan6.proto='dhcpv6'
)"};

constexpr std::string_view kSystem{R"(system.@system[0]=system
system.@system[0].hostname='R'
system.led_wan=led
system.led_wan.name='WAN'
system.led_wan.dev='eth1'
)"};

// The jacks of the EA0326GMP and of the RE-CP-03.
const Strings kNokia{"lan1", "lan2", "lan3", "eth1"};
const Strings kJdcloud{"lan1", "lan2", "lan3", "lan4", "eth1"};

UciPackage parse(std::string_view text, std::string_view package = "network") {
	const auto result = parse_uci_show(text, package);
	EXPECT_TRUE(result);
	return result.value_or(UciPackage{});
}

UciPackage network_with(std::string_view more) { return parse(std::string{kNetwork} + std::string{more}); }

// Applies the plan, and checks that a second one finds nothing left to do.
UciPackage assigned(const UciPackage& network, std::string_view jack, const Strings& present = kNokia) {
	const UciPackage system{parse(kSystem, "system")};
	const auto plan = plan_assign(network, system, jack, present);
	EXPECT_EQ(plan.error, "");
	const auto after = apply(network, plan.network);
	const auto again = plan_assign(after, apply(system, plan.system), jack, present);
	EXPECT_EQ(again.error, "");
	EXPECT_TRUE(again.empty());
	return after;
}

void expect_refused(const UciPackage& network, std::string_view jack, const Strings& present = kNokia) {
	const auto plan = plan_assign(network, parse(kSystem, "system"), jack, present);
	EXPECT_NE(plan.error, "");
	EXPECT_TRUE(plan.empty());
}

Strings ports(const UciPackage& network) { return find_section(network, "@device[0]")->words("ports"); }

TEST(UciShow, ReadsQuotesListsAndLines) {
	const auto network = parse(kNetwork);
	ASSERT_EQ(network.size(), 5U);
	const auto* wan = find_section(network, "wan");
	ASSERT_NE(wan, nullptr);
	EXPECT_EQ(wan->get("password"), "it's a = \"secret\"\nof two lines");
	EXPECT_EQ(wan->options.at("dns"), (Strings{"1.1.1.1", "8.8.8.8"}));
	EXPECT_EQ(ports(network), (Strings{"lan1", "lan2", "lan3"}));
}

TEST(UciShow, RejectsDamage) {
	for (const char* const text : {"network", "system.a=b", "network.=b", "network.wan.device='eth1'", "network.wan=interface\nnetwork.wan.device='eth1",
	                               "network.wan=interface\nnetwork.wan.device=eth1", "network.wan=interface\nnetwork.wan.device='a'b"})
		EXPECT_FALSE(parse_uci_show(text, "network")) << text;
}

TEST(Assign, MovesTheWanToAnyJack) {
	const auto before = parse(kNetwork);
	for (const auto& jack : kNokia) {
		const auto after = assigned(before, jack);
		EXPECT_EQ(find_section(after, "wan")->get("device"), jack);
		EXPECT_EQ(find_section(after, "wan6")->get("device"), jack);
		auto expected = Strings{};
		for (const auto& other : kNokia) {
			if (other != jack) expected.emplace_back(other);
		}
		EXPECT_EQ(ports(after), expected);

		// Nothing else is different, account included.
		auto undone = after;
		undone[1].options.at("ports") = {"lan1", "lan2", "lan3"};
		undone[3].options.at("device") = {"eth1"};
		undone[4].options.at("device") = {"eth1"};
		EXPECT_EQ(undone, before);
	}
}

TEST(Assign, PresentWanNeedsNoChange) { EXPECT_TRUE(plan_assign(parse(kNetwork), parse(kSystem, "system"), "eth1", kNokia).empty()); }

TEST(Assign, AJackInBothPlacesIsRepaired) {
	auto network = parse(kNetwork);
	network[1].options.at("ports") = {"lan1", "eth1", "lan2", "usb0", "eth1"};
	EXPECT_EQ(ports(assigned(network, "eth1")), (Strings{"lan1", "lan2", "usb0", "lan3"}));
	EXPECT_EQ(separate_wan_jack(network), "");
}

TEST(Assign, PortsInOneStringAreUnderstood) {
	auto network = parse(kNetwork);
	network[1].options.at("ports") = {"lan1 lan2 lan3"};
	EXPECT_EQ(ports(assigned(network, "lan2")), (Strings{"lan1", "lan3", "eth1"}));
}

TEST(Assign, TheLedFollows) {
	const auto plan = plan_assign(parse(kNetwork), parse(kSystem, "system"), "lan3", kNokia);
	ASSERT_EQ(plan.system.size(), 1U);
	EXPECT_EQ(batch_text("system", plan.system), "set system.led_wan.dev='lan3'\n");
	EXPECT_TRUE(plan_assign(parse(kNetwork), {}, "lan3", kNokia).system.empty());
}

TEST(Assign, WithoutAWanOnlyTheBridgeChanges) {
	const auto network = parse(R"(network.@device[0]=device
network.@device[0].name='br-lan'
network.@device[0].ports='lan1' 'lan2' 'lan3' 'eth1'
network.lan=interface
network.lan.device='br-lan'
)");
	const auto plan = plan_assign(network, parse(kSystem, "system"), "lan1", kNokia);
	EXPECT_EQ(plan.error, "");
	EXPECT_FALSE(plan.has_wan);
	ASSERT_EQ(plan.network.size(), 1U);
	EXPECT_EQ(batch_text("network", plan.network),
	          "delete network.@device[0].ports\nadd_list network.@device[0].ports='lan2'\nadd_list network.@device[0].ports='lan3'\n"
	          "add_list network.@device[0].ports='eth1'\n");
}

TEST(Assign, AliasOfTheWanIsLeftAlone) {
	auto network = parse(kNetwork);
	network[4].options.at("device") = {"@wan"};
	EXPECT_EQ(find_section(assigned(network, "lan1"), "wan6")->get("device"), "@wan");
}

TEST(Assign, VlansAreRefused) {
	expect_refused(network_with("network.iptv=interface\nnetwork.iptv.device='lan2.10'\n"), "lan2");
	expect_refused(network_with("network.iptv=interface\nnetwork.iptv.device='eth1.500'\n"), "lan2");  // on the old jack
	expect_refused(network_with("network.v=bridge-vlan\nnetwork.v.device='br-lan'\nnetwork.v.vlan='10'\nnetwork.v.ports='lan2:t' 'lan3'\n"), "lan2");
	expect_refused(network_with("network.v=bridge-vlan\nnetwork.v.device='br-lan'\nnetwork.v.vlan='10'\nnetwork.v.ports='lan3'\n"), "lan2");
	expect_refused(network_with("network.d=device\nnetwork.d.type='8021q'\nnetwork.d.ifname='lan2'\nnetwork.d.name='iptv'\n"), "lan2");
	auto network = parse(kNetwork);
	network[3].options.at("device") = {"eth1.500"};
	expect_refused(network, "lan2");
	expect_refused(network, "eth1");
	network = network_with("network.d=device\nnetwork.d.type='8021q'\nnetwork.d.ifname='eth1'\nnetwork.d.name='inet'\n");
	network[3].options.at("device") = {"inet"};
	expect_refused(network, "lan2");
	network = parse(kNetwork);
	network[1].options.at("ports") = {"lan1", "lan2.7", "lan3"};
	expect_refused(network, "lan2");
}

TEST(Assign, JacksOfOtherNetworksAreNotTaken) {
	expect_refused(network_with("network.guest=interface\nnetwork.guest.device='lan2'\n"), "lan2");
	expect_refused(network_with("network.g=device\nnetwork.g.type='bridge'\nnetwork.g.name='br-guest'\nnetwork.g.ports='lan2'\n"), "lan2");
	expect_refused(network_with("network.modem=interface\nnetwork.modem.device='eth1'\n"), "lan2");

	auto network = network_with("network.guest=interface\nnetwork.guest.device='lan3'\n");
	network[1].options.at("ports") = {"lan1", "lan2"};
	EXPECT_EQ(ports(assigned(network, "lan2")), (Strings{"lan1", "eth1"}));
}

TEST(Assign, OddConfigurationsAreRefused) {
	expect_refused(parse(kNetwork), "wlan0");
	expect_refused(parse(kNetwork), "");
	expect_refused({}, "lan1");
	expect_refused(network_with("network.d=device\nnetwork.d.name='br-lan'\n"), "lan1");
	auto network = parse(kNetwork);
	network[1].options.at("ports") = {"lan1", "a'b"};
	expect_refused(network, "lan1");
	network = network_with("network.d=device\nnetwork.d.type='bridge'\nnetwork.d.name='br-wan'\nnetwork.d.ports='eth1'\n");
	network[3].options.at("device") = {"br-wan"};
	expect_refused(network, "lan1");
}

// A RE-CP-03 as main router: the provider at lan4, a VLAN from the page "switch".
constexpr std::string_view kMainRouter{R"(network.@device[0]=device
network.@device[0].name='br-lan'
network.@device[0].type='bridge'
network.@device[0].ports='lan1 lan2 lan3 eth1'
network.@device[0].vlan_filtering='1'
network.lan=interface
network.lan.device='br-lan'
network.wan=interface
network.wan.device='lan4'
network.wan.proto='pppoe'
network.wan6=interface
network.wan6.device='@wan'
network.pv20=portvlan
network.pv20.vid='20'
network.pv20.ports='lan1:t' 'lan2:t' 'lan3:u' 'eth1:t'
network.vlan20=interface
network.vlan20.device='br-lan.20'
)"};

TEST(Assign, FiveJacksWithPortVlans) {
	const auto before = parse(kMainRouter);
	const auto after = assigned(before, "eth1", kJdcloud);
	EXPECT_EQ(find_section(after, "wan")->get("device"), "eth1");
	EXPECT_EQ(find_section(after, "wan6")->get("device"), "@wan");
	EXPECT_EQ(ports(after), (Strings{"lan1", "lan2", "lan3", "lan4"}));
	EXPECT_EQ(find_section(after, "pv20")->words("ports"), (Strings{"lan1:t", "lan2:t", "lan3:u", "lan4:t"}));
	const auto back = assigned(after, "lan4", kJdcloud);
	EXPECT_EQ(ports(back), (Strings{"lan1", "lan2", "lan3", "eth1"}));
	EXPECT_EQ(*find_section(back, "pv20"), *find_section(before, "pv20"));
	EXPECT_TRUE(plan_assign(before, {}, "lan4", kJdcloud).empty());
}

TEST(Assign, AJackOfAPortVlanIsNotTaken) {
	auto network = parse(kMainRouter);
	expect_refused(network, "lan3", kJdcloud);
	network[4].options.insert_or_assign("disabled", Strings{"1"});
	EXPECT_EQ(ports(assigned(network, "lan3", kJdcloud)), (Strings{"lan1", "lan2", "eth1", "lan4"}));
}

TEST(Assign, AnUnknownVlanOfTheBridgeIsStillRefused) {
	expect_refused(parse(std::string{kMainRouter} + "network.iptv=interface\nnetwork.iptv.device='br-lan.30'\n"), "eth1", kJdcloud);
}

TEST(Assign, AMissingJackIsNeverUsed) {
	expect_refused(parse(kNetwork), "lan4");
	EXPECT_EQ(ports(assigned(parse(kNetwork), "lan1")), (Strings{"lan2", "lan3", "eth1"}));
}

}  // namespace
}  // namespace wandetect

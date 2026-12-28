#include <gtest/gtest.h>

#include "platform/config.hpp"
#include "platform/uplink_setup.hpp"

using namespace mesh;
using namespace mesh::platform;

namespace {
const UplinkTarget kFirst{MacAddr{{2, 0, 0, 0, 0, 1}}, 36};
const UplinkTarget kSecond{MacAddr{{2, 0, 0, 0, 0, 1}}, 149};
const BssConfig kNetwork{"Home", Security::wpa2, "password", true, true};
}  // namespace

TEST(UplinkSetup, NeedsNetworkAndAccessPoint) {
	UplinkSetup setup{Band::ghz5, std::nullopt};
	EXPECT_FALSE(setup.wanted());
	setup.set_backhaul(kNetwork);
	EXPECT_FALSE(setup.wanted());
	setup.set_targets({{Band::ghz2, {kFirst.bssid, 6}}});
	EXPECT_FALSE(setup.wanted()) << "other band";
	setup.set_targets({{Band::ghz5, kFirst}});
	EXPECT_EQ(setup.wanted(), (SavedUplink{Band::ghz5, kNetwork, kFirst}));
	setup.set_backhaul(std::nullopt);
	EXPECT_FALSE(setup.wanted());
}

TEST(UplinkSetup, RemembersAndFollows) {
	const SavedUplink saved{Band::ghz5, kNetwork, kFirst};
	UplinkSetup setup{Band::ghz5, saved};
	EXPECT_EQ(setup.wanted(), saved);
	setup.set_targets({});
	setup.set_targets({{Band::ghz5, {}}});
	EXPECT_EQ(setup.wanted(), saved) << "the controller has not told yet";
	setup.set_targets({{Band::ghz5, kSecond}});
	EXPECT_EQ(setup.wanted()->target, kSecond);
	EXPECT_FALSE((UplinkSetup{Band::ghz2, saved}.wanted()));
}

namespace {
// /etc/config/wireless after the driver module moved the uplink to this channel.
UciPackage wireless_on(const std::string& channel) {
	return *parse_uci("config wifi-device 'radio'\n\toption band '5g'\n\toption channel '" + channel +
	                  "'\nconfig wifi-iface 'meshd_uplink'\n\toption mode 'sta'\n\toption device 'radio'\n\toption bssid '02:00:00:00:00:01'\n"
	                  "\toption ssid 'Home'\n\toption encryption 'psk2'\n\toption key 'password'\n");
}
std::optional<UplinkTarget> written(const std::string& channel) { return configured_target(wireless_on(channel), Band::ghz5); }
}  // namespace

TEST(UplinkSetup, RememberedTargetDoesNotPullBackAtStart) {
	const auto saved = read_saved_uplink(wireless_on("149"), target_text(Band::ghz5, kFirst));
	ASSERT_TRUE(saved);
	UplinkSetup setup{Band::ghz5, saved};
	setup.follow(written("149"));
	EXPECT_EQ(setup.wanted()->target, kSecond);
}

TEST(UplinkSetup, RepeatedTargetDoesNotPullBackWhileRunning) {
	UplinkSetup setup{Band::ghz5, std::nullopt};
	setup.set_targets({{Band::ghz5, kFirst}});
	setup.follow(written("36"));
	setup.follow(written("149"));               // moved by the driver module
	setup.set_targets({{Band::ghz5, kFirst}});  // the engine still has the old message
	setup.set_backhaul(kNetwork);               // a new key makes it apply again
	EXPECT_EQ(setup.wanted()->target, kSecond);
	setup.set_targets({{Band::ghz5, {kFirst.bssid, 44}}});
	EXPECT_EQ(setup.wanted()->target.channel, 44) << "news from the controller";
}

TEST(UplinkSetup, NewTargetWinsUntilItIsWritten) {
	UplinkSetup setup{Band::ghz5, SavedUplink{Band::ghz5, kNetwork, kFirst}};
	setup.set_targets({{Band::ghz5, kSecond}});
	setup.follow(written("36"));  // not written yet
	EXPECT_EQ(setup.wanted()->target, kSecond);
	setup.follow(written("149"));
	setup.follow(written("40"));
	EXPECT_EQ(setup.wanted()->target.channel, 40);
}

TEST(UplinkSetup, FollowsOnlyTheSameAccessPoint) {
	const UplinkTarget other{MacAddr{{2, 0, 0, 0, 0, 2}}, 36};
	UplinkSetup setup{Band::ghz5, SavedUplink{Band::ghz5, kNetwork, other}};
	setup.follow(written("149"));
	setup.follow(std::nullopt);
	EXPECT_EQ(setup.wanted()->target, other);
	EXPECT_FALSE(written("auto"));
	EXPECT_FALSE(written("0"));
	EXPECT_FALSE(written("300"));
	EXPECT_FALSE(configured_target(wireless_on("36"), Band::ghz2));
	EXPECT_FALSE(configured_target({}, Band::ghz5));
}

TEST(UplinkSetup, FollowsTheAccessPointToItsNewAddress) {
	const UplinkTarget before{MacAddr{{0xCA, 0, 0, 0xA2, 0, 2}}, 36}, after{MacAddr{{0xCA, 0, 0, 0xB2, 0, 2}}, 149};
	UplinkSetup setup{Band::ghz5, SavedUplink{Band::ghz5, kNetwork, before}};
	setup.follow(before);
	setup.follow(after);  // found by the driver module
	EXPECT_EQ(setup.wanted()->target, after);
}

TEST(UplinkSetup, TargetText) {
	const auto text = target_text(Band::ghz5, kFirst);
	EXPECT_EQ(text, "5g 02:00:00:00:00:01 36\n");
	EXPECT_EQ(parse_target(text, Band::ghz5), kFirst);
	EXPECT_FALSE(parse_target(text, Band::ghz2));
	for (std::size_t n{0}; n < text.size(); ++n) EXPECT_FALSE(parse_target(std::string_view{text}.substr(0, n), Band::ghz5)) << n;
	for (const auto* bad : {"5g 00:00:00:00:00:00 36\n", "5g ff:ff:ff:ff:ff:ff 36\n", "5g 02:00:00:00:00:01 6\n", "5g 02:00:00:00:00:01 300\n",
	                        "5g 02:00:00:00:00:01 36 \n", "5g 02:00:00:00:00:01  36\n", "5g 02:00:00:00:00:01 37\n"}) {
		EXPECT_FALSE(parse_target(bad, Band::ghz5)) << bad;
	}
}

#include <gtest/gtest.h>

#include <algorithm>

#include "platform/backhaul.hpp"

using namespace mesh;
using namespace mesh::platform;
using namespace std::chrono_literals;

namespace {

const MacAddr kAlMac{{0x42, 1, 2, 0xAB, 0xCD, 0xEF}};
const MacAddr kRuid{{2, 0, 0, 0, 0, 5}};

wsc::RandomSource counting() {
	return [next = 0](std::span<std::uint8_t> out) mutable {
		for (auto& octet : out) octet = static_cast<std::uint8_t>(next++);
	};
}

struct FakeRadio : RadioControl {
	std::vector<RadioInfo> radios() const override { return present; }
	std::vector<BssInfo> networks() const override { return {}; }
	std::vector<StationInfo> stations() const override { return {}; }
	std::uint8_t channel_utilization(const MacAddr&) const override { return 0; }
	bool apply(const std::map<MacAddr, std::vector<BssConfig>>& networks) override {
		applied.push_back(networks);
		return accepts;
	}
	bool send_btm(const BtmRequest&) override { return false; }
	bool request_beacon_report(const BeaconRequest&) override { return false; }
	bool disconnect(const MacAddr&, const MacAddr&) override { return false; }
	bool block(const MacAddr&, const MacAddr&, std::chrono::seconds) override { return false; }
	bool unblock(const MacAddr&, const MacAddr&) override { return false; }
	bool set_channel(const MacAddr&, std::uint8_t) override { return false; }

	void add(const char* name, const MacAddr& ruid) {
		RadioInfo info;
		info.name = name;
		info.ruid = ruid;
		present.push_back(info);
	}

	std::vector<RadioInfo> present;
	std::vector<std::map<MacAddr, std::vector<BssConfig>>> applied;
	bool accepts{true};
};

UciPackage radio(const std::string& options, const std::string& band = "5g") {
	return *parse_uci("config wifi-device 'other'\n\toption band '" + std::string{band == "5g" ? "2g" : "5g"} + "'\n\toption channel 'auto'\n" +
	                  "config wifi-device 'radio'\n\toption band '" + band + "'\n" + options);
}

}  // namespace

TEST(Backhaul, OwnNameAndKey) {
	const auto network = make_backhaul(kAlMac, counting());
	EXPECT_EQ(network.ssid, "mesh-abcdef");
	EXPECT_EQ(network.key.size(), 63U);
	EXPECT_TRUE(std::ranges::all_of(network.key, [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }));
	EXPECT_EQ(network.security, Security::wpa2);
	EXPECT_FALSE(network.fronthaul);
	EXPECT_TRUE(network.backhaul);
	EXPECT_NE(make_backhaul(kAlMac, wsc::RandomSource{[](std::span<std::uint8_t> out) { std::ranges::fill(out, std::uint8_t{7}); }}).key, network.key);
	EXPECT_EQ(parse_backhaul(backhaul_text(network)), network);
}

TEST(Backhaul, DamagedFileIsNotUsed) {
	for (const std::string text :
	     {"", "\n", "mesh-abcdef", "mesh-abcdef\n", "mesh-abcdef\nlong enough", "mesh-abcdef\nshort\n", "\nlong enough\n", "a\nlong enough\nmore\n"}) {
		EXPECT_FALSE(parse_backhaul(text)) << text;
	}
}

TEST(Backhaul, NeedsAFixedChannelWithoutRadar) {
	for (const std::string channel : {"36", "48", "149", "165"}) {
		const auto place = find_backhaul_place(radio("\toption channel '" + channel + "'\n"), Band::ghz5);
		EXPECT_EQ(place.device, "radio") << channel;
		EXPECT_EQ(place.problem, "");
	}
	for (const std::string channel : {"auto", "0", "", "52", "100", "144", "6", "37", "36x", "300"}) {
		const auto place = find_backhaul_place(radio("\toption channel '" + channel + "'\n"), Band::ghz5);
		EXPECT_EQ(place.device, "") << channel;
		EXPECT_EQ(place.problem, "無線回程要先把 Wi-Fi 設成固定頻道（36 到 48 或 149 以上）。");
	}
	EXPECT_EQ(find_backhaul_place(radio(""), Band::ghz5).device, "");
	EXPECT_EQ(find_backhaul_place(radio("\toption channel '36'\n\toption disabled '1'\n"), Band::ghz5).device, "");
	EXPECT_EQ(find_backhaul_place(radio("\toption channel '6'\n", "2g"), Band::ghz2).device, "radio");
	EXPECT_FALSE(find_backhaul_place(radio("\toption channel 'auto'\n", "2g"), Band::ghz2).problem.empty());
}

TEST(Backhaul, FindsWhereItIsOn) {
	const std::string own{"config wifi-iface 'meshd_radio_1'\n\toption device 'radio'\n\toption mode 'ap'\n\toption multi_ap '1'\n"};
	EXPECT_EQ(radios_with_backhaul(radio(own)), std::vector<std::string>{"radio"});
	EXPECT_TRUE(radios_with_backhaul(radio(own + "\toption disabled '1'\n")).empty());
	EXPECT_TRUE(radios_with_backhaul(radio(own + "\toption multi_ap '2'\n")).empty());
}

struct BackhaulOfferTest : testing::Test {
	FakeRadio radio;
	BackhaulOffer offer{radio};
	const BssConfig network{make_backhaul(kAlMac, counting())};
	Time now{};
	void after(std::chrono::seconds time) { offer.tick(now += time); }
};

TEST_F(BackhaulOfferTest, NamesOnlyItsRadioAndAsksOnce) {
	radio.add("other", MacAddr{{2, 0, 0, 0, 0, 4}});
	radio.add("radio", kRuid);
	offer.want({{"radio", {network}}});
	after(0s);
	ASSERT_EQ(radio.applied.size(), 1U);
	EXPECT_EQ(radio.applied[0], (std::map<MacAddr, std::vector<BssConfig>>{{kRuid, {network}}}));
	offer.finished(true, now);
	offer.want({{"radio", {network}}});  // the file has changed because of us
	after(3600s);
	EXPECT_EQ(radio.applied.size(), 1U);
}

TEST_F(BackhaulOfferTest, WaitsForTheRadioAndUsesItsPresentId) {
	offer.want({{"radio", {network}}});
	after(0s);
	EXPECT_TRUE(radio.applied.empty());
	radio.add("radio", kRuid);
	after(30s);
	ASSERT_EQ(radio.applied.size(), 1U);
	radio.present.clear();
	const MacAddr other{{2, 0, 0, 0, 0, 6}};
	radio.add("radio", other);  // the new network has changed the addresses
	offer.finished(true, now);
	offer.want({{"radio", {}}});
	after(1s);
	ASSERT_EQ(radio.applied.size(), 2U);
	EXPECT_EQ(radio.applied[1], (std::map<MacAddr, std::vector<BssConfig>>{{other, {}}}));
}

TEST_F(BackhaulOfferTest, FailuresAreRepeatedEverMoreSeldom) {
	radio.add("radio", kRuid);
	offer.want({{"radio", {}}});
	int attempts{0};
	for (int minute{0}; minute < 24 * 60 * 2; ++minute) {
		const auto before = radio.applied.size();
		after(30s);
		if (radio.applied.size() == before) continue;
		++attempts;
		// The driver module writes the file, and then puts it back.
		offer.want({});
		offer.finished(false, now);
		offer.want({{"radio", {}}});
	}
	EXPECT_GE(attempts, 20);
	EXPECT_LE(attempts, 40);
	radio.accepts = false;
	const auto before = radio.applied.size();
	for (int i{0}; i < 60; ++i) after(60s);
	EXPECT_LE(radio.applied.size(), before + 1);
}

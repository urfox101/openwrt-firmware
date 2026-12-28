#include <gtest/gtest.h>

#include "requests.hpp"

namespace mesh::mtwifi {
namespace {

const MacAddr kStation{{0x02, 0x11, 0x22, 0x33, 0x44, 0x55}};
const MacAddr kTarget{{0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03}};

TEST(Requests, QueryIsZeroedAndFullLength) {
	Bytes expected(420, 0);
	expected[0] = 7;
	expected[2] = 0x34;
	expected[3] = 0x12;
	EXPECT_EQ(query(abi::Query::stations, 0x1234), expected);
	EXPECT_EQ(query(abi::Query::channel_utilization, 1)[0], 12);
	EXPECT_EQ(query(abi::Query::uplink, 1)[0], 13);
}

TEST(Requests, BtmWithTarget) {
	BtmRequest request{kStation, kTarget, {{kTarget, 115, 36}}};
	const Bytes expected{
	    5,    41,   0,    0,    0,                                   // command, length 19 + 22
	    9,    0,    0,    0,                                         // interface
	    0x02, 0x11, 0x22, 0x33, 0x44, 0x55, 7,    5,    0, 0,    0,  // station, token, timeout
	    22,   0,    0,    0,                                         // frame length
	    3,    0,    0,    255,                                       // candidates and abridged
	    52,   16,   0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03, 7, 0x18, 0, 0, 115, 36, 9, 3, 1, 255,
	};
	EXPECT_EQ(btm_command(request, 9, 7), expected);
}

TEST(Requests, BtmDisassociationTimerRoundsUp) {
	BtmRequest request{kStation, kTarget, {}, true, false, 1001};
	EXPECT_EQ(btm_frame(request), (Bytes{4, 11, 0, 255}));
}

TEST(Requests, BtmRefusesNonsense) {
	EXPECT_FALSE(btm_command({MacAddr{}, kTarget, {}}, 1, 1));
	EXPECT_FALSE(btm_command({kStation, kTarget, {{MacAddr{}, 0, 36}}}, 1, 1));
	EXPECT_FALSE(btm_command({kStation, kTarget, {{kTarget, 0, 0}}}, 1, 1));
	const BtmRequest many{kStation, kTarget, std::vector<BtmTarget>(500, BtmTarget{kTarget, 81, 6})};
	EXPECT_LE(btm_command(many, 1, 1)->size(), 1000U);
}

TEST(Requests, BeaconRequest) {
	const auto command = beacon_command({kStation, 115, 36, MacAddr{}, "Net"});
	ASSERT_TRUE(command);
	Bytes expected(146, 0);
	expected[0] = 5;
	expected[1] = 141;
	std::copy(kStation.octets.begin(), kStation.octets.end(), expected.begin() + 5);
	expected[5 + 8] = 115;
	expected[5 + 9] = 36;
	expected[5 + 12] = 50;
	std::fill_n(expected.begin() + 5 + 14, 6, std::uint8_t{0xFF});
	expected[5 + 21] = 3;
	expected[5 + 22] = 'N';
	expected[5 + 23] = 'e';
	expected[5 + 24] = 't';
	expected[5 + 55] = 5;
	expected[5 + 61] = 1;
	EXPECT_EQ(*command, expected);
}

TEST(Requests, BeaconRequestNeedsAClassAndAShortName) {
	EXPECT_FALSE(beacon_command({kStation, 0, 255, MacAddr{}, ""}));
	EXPECT_FALSE(beacon_command({kStation, 0, 36, MacAddr{}, std::string(33, 'x')}));
	EXPECT_EQ((*beacon_command({kStation, 0, 6, MacAddr{}, ""}))[5 + 8], 81);
	EXPECT_EQ((*beacon_command({kStation, 115, 255, MacAddr{}, ""}))[5 + 9], 0);
}

TEST(Requests, Capabilities) {
	EXPECT_EQ(ht_caps(Bytes{2, 2, 1, 1, 1}), (Bytes{0x5E}));
	EXPECT_EQ(vht_caps(Bytes{0xFA, 0xFF, 0xFA, 0xFF, 2, 2, 1, 1, 1, 0, 1, 0}), (Bytes{0xFF, 0xFA, 0xFF, 0xFA, 0x27, 0x60}));
	Bytes wifi6(77, 0);
	wifi6[0] = 2;
	wifi6[1] = 4;
	wifi6[2] = 0xFA;
	wifi6[3] = 0xFF;
	wifi6[4] = 0xFA;
	wifi6[5] = 0xFF;
	wifi6[14] = 2;  // streams
	wifi6[15] = 2;
	wifi6[17] = 1;  // 160 MHz
	wifi6[18] = 1;  // single user beam forming
	wifi6[24] = 1;  // downlink OFDMA
	EXPECT_EQ(he_caps(wifi6), (Bytes{4, 0xFA, 0xFF, 0xFA, 0xFF, 0x25, 0x82}));
	EXPECT_TRUE(ht_caps(Bytes{2, 2}).empty());
	EXPECT_TRUE(vht_caps(Bytes(12, 0)).empty());
	wifi6[1] = 200;
	EXPECT_TRUE(he_caps(wifi6).empty());
}

TEST(Requests, OperatingClasses) {
	Bytes data(241, 0);
	data[0] = 3;
	data[1] = 115;
	data[2] = 3;
	data[3] = 36;
	data[4] = 40;
	data[5] = 44;
	data[16] = 7;  // unknown class
	data[17] = 1;
	data[31] = 128;
	data[32] = 200;  // more than fit
	data[33] = 42;
	const auto classes = operating_classes(data, 23);
	ASSERT_EQ(classes.size(), 2U);
	EXPECT_EQ(classes[0], (OperatingClass{115, 23, {48}}));
	EXPECT_EQ(classes[1], (OperatingClass{128, 23, {58, 106, 122, 138, 155}}));
	EXPECT_TRUE(operating_classes(Bytes(10, 1), 23).empty());
}

}  // namespace
}  // namespace mesh::mtwifi

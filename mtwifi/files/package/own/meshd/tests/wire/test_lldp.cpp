#include <gtest/gtest.h>

#include <random>

#include "mesh/al.hpp"
#include "samples.hpp"

using namespace samples;

TEST(Lldp, ExactOctets) {
	const auto octets = encode_lldp(mac(1), mac(2));
	EXPECT_EQ(octets, (Bytes{0x02, 7, 4, 0x02, 0x11, 0x22, 0x33, 0x44, 1, 0x04, 7, 3, 0x02, 0x11, 0x22, 0x33, 0x44, 2, 0x06, 2, 0, 180, 0, 0}));
	auto padded = octets;
	padded.resize(46);
	const auto info = decode_lldp(padded);
	ASSERT_TRUE(info);
	EXPECT_EQ(info->al_mac, mac(1));
	EXPECT_EQ(info->port_mac, mac(2));
}

TEST(Lldp, RejectsTruncatedOtherAndRandom) {
	const auto octets = encode_lldp(mac(1), mac(2));
	for (std::size_t length = 0; length < octets.size(); ++length) EXPECT_FALSE(decode_lldp(ByteView{octets}.first(length))) << length;
	for (const std::size_t at : {std::size_t{2}, std::size_t{11}}) {  // subtypes
		auto other = octets;
		other[at] = 7;
		EXPECT_FALSE(decode_lldp(other));
	}
	auto leaving = octets;
	leaving[21] = 0;
	EXPECT_FALSE(decode_lldp(leaving));

	std::mt19937 random{88};
	std::size_t accepted{0};
	for (int i = 0; i < 100000; ++i) {
		auto changed = octets;
		for (auto n = 1 + random() % 3; n > 0; --n) changed[random() % changed.size()] = static_cast<std::uint8_t>(random());
		if (random() % 4 == 0) changed.resize(random() % changed.size());
		if (decode_lldp(changed)) ++accepted;
	}
	EXPECT_GT(accepted, 100U);
}

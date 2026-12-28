#include <gtest/gtest.h>

#include <memory>
#include <random>

#include "packets.hpp"

namespace wandetect {
namespace {

using namespace test;

bool nothing(const Bytes& frame) {
	// A copy of exactly this size, so that a sanitizer sees every octet read too much.
	const auto exact = std::make_unique<std::uint8_t[]>(frame.size());
	std::copy(frame.begin(), frame.end(), exact.get());
	return std::holds_alternative<std::monostate>(parse_frame({exact.get(), frame.size()}));
}

TEST(Discover, IsAValidQuestion) {
	const auto frame = build_discover(kAsked);
	EXPECT_EQ(frame.size(), 14U + 20 + 8 + 300);
	EXPECT_EQ(frame[284], 1);  // DISCOVER, never a REQUEST
	EXPECT_EQ(frame[52] & 0x80, 0x80);
	const auto parsed = parse_frame(frame);
	const auto* seen = std::get_if<SeenQuestion>(&parsed);
	ASSERT_NE(seen, nullptr);
	EXPECT_EQ(seen->id, kAsked.id);
	EXPECT_EQ(seen->client, kOurs);

	// The UDP checksum with its pseudo header adds up.
	std::uint32_t sum{0xFFFF + 0xFFFF + 17 + 308};
	for (std::size_t i{34}; i < frame.size(); i += 2) sum += static_cast<std::uint32_t>(frame[i]) << 8U | frame[i + 1];
	while (sum > 0xFFFF) sum = (sum & 0xFFFF) + (sum >> 16U);
	EXPECT_EQ(sum, 0xFFFFU);
}

TEST(Padi, IsAValidQuestion) {
	const auto frame = build_padi(kAsked);
	EXPECT_EQ(frame.size(), 60U);
	EXPECT_EQ(frame[15], 0x09);
	const auto parsed = parse_frame(frame);
	const auto* seen = std::get_if<SeenQuestion>(&parsed);
	ASSERT_NE(seen, nullptr);
	EXPECT_EQ(seen->id, kAsked.id);
	EXPECT_EQ(seen->client, kOurs);
}

TEST(Offer, IsRead) {
	const auto parsed = parse_frame(offer());
	const auto* found = std::get_if<DhcpOffer>(&parsed);
	ASSERT_NE(found, nullptr);
	EXPECT_EQ(found->id, kAsked.id);
	EXPECT_EQ(found->client, kOurs);
	EXPECT_EQ(found->from, kServer);
	EXPECT_EQ(found->server, ip(100, 64, 0, 1));
	EXPECT_EQ(found->address, ip(100, 64, 0, 9));
	EXPECT_EQ(found->mask, ip(255, 255, 255, 0));
	EXPECT_EQ(found->gateway, ip(100, 64, 0, 1));
}

TEST(Offer, WithoutServerOptionTakesTheSender) {
	const auto parsed = parse_frame(reply_with({53, 1, 2, 255}));
	const auto* found = std::get_if<DhcpOffer>(&parsed);
	ASSERT_NE(found, nullptr);
	EXPECT_EQ(found->server, ip(100, 64, 0, 1));
	EXPECT_EQ(found->gateway, 0U);
}

TEST(Offer, OtherMessagesDoNotCount) {
	OfferText text;
	for (const unsigned type : {0U, 1U, 3U, 4U, 5U, 6U, 8U}) {
		text.type = type;
		EXPECT_TRUE(nothing(offer(text))) << type;
	}
}

TEST(Offer, EveryTruncationIsRejected) {
	const Bytes whole{offer()};
	for (std::size_t size{0}; size < whole.size(); ++size) EXPECT_TRUE(nothing({whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size)})) << size;
}

TEST(Offer, LyingLengthsAreRejected) {
	Bytes frame{offer()};
	put16(frame, 16, 0xFFFF);  // IP longer than the frame
	fix_ip_checksum(frame);
	EXPECT_TRUE(nothing(frame));

	frame = offer();
	put16(frame, 38, 0xFFFF);  // UDP longer than IP
	EXPECT_TRUE(nothing(frame));
	put16(frame, 38, 4);
	EXPECT_TRUE(nothing(frame));

	frame = offer();
	frame[14] = 0x4F;  // IP options that are not there
	EXPECT_TRUE(nothing(frame));
	frame[14] = 0x41;
	EXPECT_TRUE(nothing(frame));
}

TEST(Offer, FragmentsAndBadChecksumsAreRejected) {
	Bytes frame{offer()};
	put16(frame, 20, 0x2000);
	fix_ip_checksum(frame);
	EXPECT_TRUE(nothing(frame));
	frame = offer();
	frame[24] ^= 1U;
	EXPECT_TRUE(nothing(frame));
}

TEST(Offer, OptionsPastTheEndAreRejected) {
	EXPECT_TRUE(nothing(reply_with({53, 1, 2, 3})));           // no length
	EXPECT_TRUE(nothing(reply_with({53, 1, 2, 3, 4, 1, 2})));  // half a value
	EXPECT_TRUE(nothing(reply_with({53, 1, 2, 3, 255, 1, 2, 3, 4})));
}

TEST(Offer, OptionsOfTheWrongSizeAreIgnored) {
	const auto parsed = parse_frame(reply_with({53, 1, 2, 3, 0, 1, 2, 255, 0, 54, 1, 9, 3, 5, 1, 2, 3, 4, 5, 255}));
	const auto* found = std::get_if<DhcpOffer>(&parsed);
	ASSERT_NE(found, nullptr);
	EXPECT_EQ(found->gateway, 0U);
	EXPECT_EQ(found->mask, 0U);
	EXPECT_EQ(found->server, ip(100, 64, 0, 1));
}

TEST(Offer, ImpossibleAddressesDoNotCount) {
	for (const Ipv4 address : {ip(0, 0, 0, 0), ip(127, 0, 0, 1), ip(224, 0, 0, 1), ip(255, 255, 255, 255)}) {
		OfferText text;
		text.address = address;
		EXPECT_TRUE(nothing(offer(text)));
	}
	OfferText text;
	text.gateway = ip(255, 255, 255, 255);
	text.mask = ip(255, 0, 255, 0);
	const auto parsed = parse_frame(offer(text));
	EXPECT_EQ(std::get<DhcpOffer>(parsed).gateway, 0U);
	EXPECT_EQ(std::get<DhcpOffer>(parsed).mask, 0U);
}

TEST(Pado, IsRead) {
	const auto parsed = parse_frame(pado("BRAS-1"));
	const auto* found = std::get_if<PppoeOffer>(&parsed);
	ASSERT_NE(found, nullptr);
	EXPECT_EQ(found->ac, "BRAS-1");
	EXPECT_EQ(found->id, kAsked.id);
	EXPECT_EQ(found->to, kOurs);
}

TEST(Pado, WithoutOurIdOrOfAnotherKindDoesNotCount) {
	EXPECT_TRUE(nothing(pppoe(0x07, tag(0x0102, "BRAS"))));
	EXPECT_TRUE(nothing(pppoe(0x07, tag(0x0103, "abc"))));
	EXPECT_TRUE(nothing(pppoe(0x65, host_uniq(kAsked.id))));  // PADS
	Bytes frame{pado("BRAS")};
	frame[17] = 1;  // a session already
	EXPECT_TRUE(nothing(frame));
}

TEST(Pado, EveryTruncationIsRejected) {
	const Bytes whole{pado("BRAS-1")};
	for (std::size_t size{0}; size < whole.size(); ++size) EXPECT_TRUE(nothing({whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size)})) << size;
}

TEST(Pado, TagsPastTheEndAreRejected) {
	Bytes tags{host_uniq(kAsked.id)};
	tags.insert(tags.end(), {0x01, 0x02, 0xFF, 0xFF, 'x'});
	EXPECT_TRUE(nothing(pppoe(0x07, tags)));
	tags = host_uniq(kAsked.id);
	tags.insert(tags.end(), {0x01, 0x02});
	EXPECT_TRUE(nothing(pppoe(0x07, tags)));
	Bytes frame{pado("BRAS")};
	put16(frame, 18, 0xFFFF);
	EXPECT_TRUE(nothing(frame));
}

TEST(Pado, TheNameIsMadeHarmless) {
	const auto parsed = parse_frame(pado(std::string{"<script>\"'&\\\n\x01\x7F\xC3\xA9`", 18} + std::string(500, 'A')));
	const auto& name = std::get<PppoeOffer>(parsed).ac;
	EXPECT_EQ(name.size(), kMaxAcName);
	EXPECT_EQ(name.substr(0, 9), "?script??");
	for (const char c : name) {
		EXPECT_GE(c, 0x20);
		EXPECT_LE(c, 0x7E);
		EXPECT_EQ(std::string_view{"<>&\"'`\\"}.find(c), std::string_view::npos);
	}
}

TEST(Frames, RandomDamageIsHarmless) {
	std::mt19937 random{4711};
	const std::vector<Bytes> samples{offer(), pado("BRAS-1"), build_discover(kAsked), build_padi(kAsked)};
	for (int round{0}; round < 200000; ++round) {
		Bytes frame{samples[random() % samples.size()]};
		for (unsigned i{0}; i < 1 + random() % 6; ++i) frame[12 + random() % (frame.size() - 12)] = static_cast<std::uint8_t>(random());
		if (frame[12] == 0x08 && random() % 2 == 0) fix_ip_checksum(frame);
		frame.resize(random() % 4 == 0 ? random() % frame.size() : frame.size());
		(void)nothing(frame);
	}
}

}  // namespace
}  // namespace wandetect

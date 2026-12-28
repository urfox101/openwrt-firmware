#include <gtest/gtest.h>

#include <algorithm>
#include <random>

#include "mesh/cmdu.hpp"
#include "samples.hpp"

using namespace samples;
using namespace std::chrono_literals;

namespace {

const Time kStart{std::chrono::hours{1}};

Cmdu message(std::initializer_list<std::size_t> sizes) {
	Cmdu cmdu{MessageType::topology_response, 0x1234, {}};
	std::uint8_t type{0x0B};
	for (const auto size : sizes) {
		Bytes value(size);
		for (std::size_t i = 0; i < size; ++i) value[i] = static_cast<std::uint8_t>(i * 7 + type);
		cmdu.tlvs.push_back({type++, std::move(value)});
	}
	return cmdu;
}

// The other style: cut anywhere, `chunk` octets per fragment.
std::vector<Bytes> split_by_octets(const Cmdu& cmdu, std::size_t chunk) {
	Writer content;
	for (const auto& tlv : cmdu.tlvs) content.u8(tlv.type).u16(static_cast<std::uint16_t>(tlv.value.size())).bytes(tlv.value);
	content.u8(0).u16(0);
	std::vector<Bytes> payloads;
	for (std::size_t at = 0; at < content.size(); at += chunk) {
		const auto part = ByteView{content.data()}.subspan(at, std::min(chunk, content.size() - at));
		const bool last = at + chunk >= content.size();
		payloads.push_back(Writer{}
		                       .u16(0)
		                       .u16(static_cast<std::uint16_t>(cmdu.type))
		                       .u16(cmdu.mid)
		                       .u8(static_cast<std::uint8_t>(payloads.size()))
		                       .u8(last ? 0x80 : 0)
		                       .bytes(part)
		                       .take());
	}
	return payloads;
}

std::optional<Cmdu> join(const std::vector<Bytes>& payloads) {
	Reassembler reassembler;
	std::optional<Cmdu> result;
	for (const auto& payload : payloads) {
		EXPECT_FALSE(result) << "complete before the last fragment";
		result = reassembler.add(mac(1), payload, kStart);
	}
	return result;
}

}  // namespace

TEST(Cmdu, ExactOctets) {
	Cmdu cmdu{MessageType::autoconfig_search, 0xABCD, {}};
	cmdu.add(AlMac{mac(1)}).add(SearchedRole{0});
	const auto payloads = encode(cmdu, true);
	ASSERT_EQ(payloads.size(), 1U);
	EXPECT_EQ(payloads[0], (Bytes{0, 0, 0, 7, 0xAB, 0xCD, 0, 0xC0, 1, 0, 6, 2, 0x11, 0x22, 0x33, 0x44, 1, 0x0D, 0, 1, 0, 0, 0, 0}));
	EXPECT_EQ(encode(cmdu, false)[0][7], 0x80);
	const auto header = decode_header(payloads[0]);
	ASSERT_TRUE(header);
	EXPECT_EQ(header->type, MessageType::autoconfig_search);
	EXPECT_EQ(header->mid, 0xABCD);
	EXPECT_TRUE(header->last);
	EXPECT_TRUE(header->relay);
	EXPECT_FALSE(decode_header(ByteView{payloads[0]}.first(7)));
	auto version1 = payloads[0];
	version1[0] = 1;
	EXPECT_FALSE(decode_header(version1));
}

TEST(Cmdu, IgnoresPaddingAndKeepsUnknownTlvs) {
	Cmdu cmdu{MessageType::topology_query, 1, {{0xF7, {1, 2}}, {0xF7, {}}}};
	auto payload = encode(cmdu, false)[0];
	payload.resize(46);
	EXPECT_EQ(join({payload}), cmdu);
	payload.back() = 0xAA;  // some senders do not pad with zeros
	EXPECT_EQ(join({payload}), cmdu);
}

TEST(Cmdu, NeedsEndOfMessage) {
	const auto whole = encode(message({5, 9}), false)[0];
	for (std::size_t length = 0; length < whole.size(); ++length)
		EXPECT_FALSE(join({Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length))})) << length;
	EXPECT_TRUE(join({whole}));
}

TEST(Cmdu, FindSkipsMalformed) {
	Cmdu cmdu{MessageType::topology_query, 1, {{AlMac::kType, {1, 2}}}};
	EXPECT_FALSE(cmdu.find<AlMac>());
	cmdu.add(AlMac{mac(3)}).add(AlMac{mac(4)});
	EXPECT_EQ(cmdu.find<AlMac>()->mac, mac(3));
	EXPECT_EQ(cmdu.all<AlMac>().size(), 2U);
}

TEST(Fragments, SplitsAtTlvBorders) {
	const auto cmdu = message({700, 700, 700, 100});
	const auto payloads = encode(cmdu, false);
	ASSERT_EQ(payloads.size(), 2U);
	EXPECT_EQ(payloads[0].size(), 8 + 2 * 703U);
	EXPECT_EQ(payloads[0][7], 0);
	EXPECT_EQ(payloads[1][6], 1);
	EXPECT_EQ(payloads[1][7], 0x80);
	EXPECT_EQ(payloads[1][8], cmdu.tlvs[2].type);
	EXPECT_EQ(join(payloads), cmdu);
}

TEST(Fragments, EverySizeAroundTheLimit) {
	for (std::size_t size = 1480; size <= 1500; ++size) {
		for (const auto& cmdu : {message({size}), message({4, size, 4}), message({size, size})}) {
			const auto payloads = encode(cmdu, false);
			for (const auto& payload : payloads) EXPECT_LE(payload.size(), kMaxCmduSize);
			EXPECT_EQ(join(payloads), cmdu) << size;
		}
	}
}

TEST(Fragments, OneTlvLongerThanAFrame) {
	const auto cmdu = message({10, 5000, 10});
	const auto payloads = encode(cmdu, true);
	EXPECT_EQ(payloads.size(), 5U);
	for (const auto& payload : payloads) EXPECT_EQ(payload[7] & 0x40, 0x40);
	EXPECT_EQ(join(payloads), cmdu);
}

TEST(Fragments, PaddedShortFragmentInFront) {
	const auto cmdu = message({6, 1489});
	auto payloads = encode(cmdu, false);
	ASSERT_GE(payloads.size(), 2U);
	ASSERT_LT(payloads[0].size(), 46U);
	payloads[0].resize(46);
	EXPECT_EQ(join(payloads), cmdu);
	payloads[0][40] = 1;
	EXPECT_FALSE(join(payloads));
}

TEST(Fragments, SplitByOctetsInAnyOrder) {
	const auto cmdu = message({20, 300, 0, 41});
	std::mt19937 random{7};
	for (std::size_t chunk = 39; chunk < 380; ++chunk) {
		auto payloads = split_by_octets(cmdu, chunk);
		std::shuffle(payloads.begin(), payloads.end(), random);
		EXPECT_EQ(join(payloads), cmdu) << chunk;
	}
}

TEST(Fragments, DuplicatesMissingAndContradicting) {
	const auto cmdu = message({900, 900, 900});
	const auto payloads = encode(cmdu, false);
	ASSERT_EQ(payloads.size(), 3U);

	Reassembler twice;
	EXPECT_FALSE(twice.add(mac(1), payloads[0], kStart));
	EXPECT_FALSE(twice.add(mac(1), payloads[0], kStart));
	EXPECT_FALSE(twice.add(mac(1), payloads[2], kStart));
	EXPECT_FALSE(twice.add(mac(1), payloads[2], kStart));
	EXPECT_EQ(twice.add(mac(1), payloads[1], kStart), cmdu);

	Reassembler changed;
	auto other = payloads[0];
	other[20] ^= 1;
	changed.add(mac(1), payloads[0], kStart);
	changed.add(mac(1), other, kStart);
	changed.add(mac(1), payloads[1], kStart);
	EXPECT_FALSE(changed.add(mac(1), payloads[2], kStart));

	Reassembler late;
	late.add(mac(1), payloads[0], kStart);
	late.add(mac(1), payloads[1], kStart + 999ms);
	EXPECT_FALSE(late.add(mac(1), payloads[2], kStart + 1s));

	Reassembler sources;
	sources.add(mac(1), payloads[0], kStart);
	sources.add(mac(2), payloads[1], kStart);
	EXPECT_FALSE(sources.add(mac(1), payloads[2], kStart));

	// A fragment behind the last one.
	Reassembler beyond;
	auto shorter = payloads[1];
	shorter[7] = 0x80;
	beyond.add(mac(1), payloads[2], kStart);
	beyond.add(mac(1), shorter, kStart);
	EXPECT_FALSE(beyond.add(mac(1), payloads[0], kStart));
}

TEST(Fragments, MemoryIsBounded) {
	EXPECT_TRUE(encode(message({40000, 40000}), false).empty());
	EXPECT_TRUE(encode(Cmdu{MessageType::topology_query, 1, {{0x0B, Bytes(65520)}}}, false).size() > 40);

	// 256 fragments of 1500 octets are more than one message may have.
	Reassembler reassembler;
	std::optional<Cmdu> result;
	for (unsigned i = 0; i < 256; ++i) {
		Bytes payload(1500, 0x55);
		const Bytes header{0, 0, 0, 3, 0, 1, static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i == 255 ? 0x80 : 0)};
		std::copy(header.begin(), header.end(), payload.begin());
		result = reassembler.add(mac(1), payload, kStart);
		EXPECT_FALSE(result);
	}

	// The seventeenth message pushes the oldest one out.
	const auto payloads = encode(message({900, 900}), false);
	Reassembler full;
	for (std::uint8_t i = 0; i < 17; ++i) full.add(mac(i), payloads[0], kStart + std::chrono::milliseconds{i});
	EXPECT_TRUE(full.add(mac(16), payloads[1], kStart + 20ms));
	EXPECT_TRUE(full.add(mac(1), payloads[1], kStart + 20ms));
	EXPECT_FALSE(full.add(mac(0), payloads[1], kStart + 20ms));
}

TEST(Fragments, RandomInputNeverCrashes) {
	std::mt19937 random{893};
	const auto good = encode(message({900, 900, 30}), false);
	Reassembler reassembler;
	std::size_t complete{0};
	for (int i = 0; i < 100000; ++i) {
		auto payload = good[random() % good.size()];
		if (random() % 2 == 0) payload[4 + random() % 4] = static_cast<std::uint8_t>(random());
		if (random() % 4 == 0) payload[random() % payload.size()] = static_cast<std::uint8_t>(random());
		if (random() % 8 == 0) payload.resize(random() % payload.size());
		if (reassembler.add(mac(static_cast<std::uint8_t>(random() % 3)), payload, kStart + std::chrono::milliseconds{i})) ++complete;
	}
	EXPECT_GT(complete, 100U);
}

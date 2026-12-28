#include <gtest/gtest.h>

#include <random>
#include <set>

#include "samples.hpp"

using namespace samples;

namespace {

#define M(last) 0x02, 0x11, 0x22, 0x33, 0x44, last

template <class T>
void expect_octets(const T& content, const Bytes& octets) {
	EXPECT_EQ(content.encode(), octets);
	const auto decoded = T::decode(octets);
	ASSERT_TRUE(decoded);
	EXPECT_EQ(*decoded, content);
}

}  // namespace

TEST(Tlv, ExactOctets1905) {
	expect_octets(AlMac{mac(1)}, {M(1)});
	expect_octets(DeviceInformation{mac(1), {{mac(2), 0x0001, {}}, {mac(3), 0x0108, {M(3), 0, 2, 42, 0}}}},
	              {M(1), 2, M(2), 0, 1, 0, M(3), 1, 8, 10, M(3), 0, 2, 42, 0});
	expect_octets(BridgingCapability{{{mac(2), mac(3)}, {mac(4)}}}, {2, 2, M(2), M(3), 1, M(4)});
	expect_octets(Non1905Neighbors{mac(2), {mac(5), mac(6)}}, {M(2), M(5), M(6)});
	expect_octets(Neighbors1905{mac(2), {{mac(7), true}, {mac(8), false}}}, {M(2), M(7), 0x80, M(8), 0});
	expect_octets(LinkMetricQuery{std::nullopt, 2}, {0, 2});
	expect_octets(LinkMetricQuery{mac(7), 0}, {1, M(7), 0});
	expect_octets(TxLinkMetric{mac(1), mac(7), {{mac(2), mac(9), 0x0001, true, 3, 0x01020304, 940, 100, 1000}}},
	              {M(1), M(7), M(2), M(9), 0, 1, 1, 0, 0, 0, 3, 1, 2, 3, 4, 0x03, 0xAC, 0, 100, 0x03, 0xE8});
	expect_octets(RxLinkMetric{mac(1), mac(7), {{mac(2), mac(9), 0x0108, 3, 0x01020304, 45}}}, {M(1), M(7), M(2), M(9), 1, 8, 0, 0, 0, 3, 1, 2, 3, 4, 45});
}

TEST(Tlv, ExactOctetsMultiAp) {
	expect_octets(SupportedService{true, true}, {2, 0, 1});
	expect_octets(SupportedService{false, true}, {1, 1});
	expect_octets(SearchedService{true}, {1, 0});
	expect_octets(OperationalBss{{{mac(3), {{mac(4), "home"}, {mac(5), ""}}}}}, {1, M(3), 2, M(4), 4, 'h', 'o', 'm', 'e', M(5), 0});
	expect_octets(AssociatedClients{{{mac(4), {{mac(20), 0x0102}}}}}, {1, M(4), 0, 1, M(20), 1, 2});
	expect_octets(RadioBasicCapabilities{mac(3), 4, {{118, -3, {52, 56}}}}, {M(3), 4, 1, 118, 0xFD, 2, 52, 56});
	expect_octets(HeCapabilities{mac(3), {4, 0xFF, 0xFA, 0xFF, 0xFA, 0x24, 0xC0}}, {M(3), 4, 0xFF, 0xFA, 0xFF, 0xFA, 0x24, 0xC0});
	expect_octets(SteeringPolicy{{mac(20)}, {}, {{mac(3), 0, 200, 70}}}, {1, M(20), 0, 1, M(3), 0, 200, 70});
	expect_octets(MetricReportingPolicy{10, {{mac(3), 70, 4, 100, true, true}}}, {10, 1, M(3), 70, 4, 100, 0xC0});
	expect_octets(ChannelPreference{mac(3), {{121, {100, 104}, 14, 7}}}, {M(3), 1, 121, 2, 100, 104, 0xE7});
	expect_octets(OperatingChannelReport{mac(3), {{115, 36}}, -2}, {M(3), 1, 115, 36, 0xFE});
	expect_octets(ClientCapability{false, {}}, {1});
	expect_octets(ClientAssociationEvent{mac(20), mac(4), true}, {M(20), M(4), 0x80});
	expect_octets(ApMetrics{mac(4), 77, 300, {0xC0, 1, 2, 3, 4, 5, 6}}, {M(4), 77, 1, 44, 0xC0, 1, 2, 3, 4, 5, 6});
	expect_octets(StationLinkMetrics{mac(20), {{mac(4), 1000, 866, 433, 120}}}, {M(20), 1, M(4), 0, 0, 3, 0xE8, 0, 0, 3, 0x62, 0, 0, 1, 0xB1, 120});
	expect_octets(BeaconMetricsQuery{mac(20), 115, 255, mac(9), 1, "ab", {{115, {36, 40}}}, {0, 11}},
	              {M(20), 115, 255, M(9), 1, 2, 'a', 'b', 1, 3, 115, 36, 40, 2, 0, 11});
	expect_octets(BeaconMetricsResponse{mac(20), 0x40, {{39, 1, 7}}}, {M(20), 0x40, 1, 39, 1, 7});
	expect_octets(SteeringRequest{mac(4), true, true, true, 5, 0x0102, {mac(20)}, {{mac(9), 115, 36}}}, {M(4), 0xE0, 0, 5, 1, 2, 1, M(20), 1, M(9), 115, 36});
	expect_octets(SteeringBtmReport{mac(4), mac(20), 0, mac(9)}, {M(4), M(20), 0, M(9)});
	expect_octets(AssociationControl{mac(4), false, 30, {mac(20)}}, {M(4), 0, 0, 30, 1, M(20)});
	expect_octets(ApCapability{true, false, true}, {0xA0});
	expect_octets(ErrorCode{2, mac(20)}, {2, M(20)});
}

TEST(Tlv, EveryTypeRoundTrips) {
	std::set<int> types;
	each([&](const char* name, const auto& content) {
		using T = std::decay_t<decltype(content)>;
		types.insert(T::kType);
		const auto decoded = T::decode(content.encode());
		ASSERT_TRUE(decoded) << name;
		EXPECT_EQ(*decoded, content) << name;
	});
	EXPECT_EQ(types.size(), 45U);  // all structs of tlv.hpp
}

TEST(Tlv, RejectsEveryTruncationAndTrailingOctets) {
	each([](const char* name, const auto& content) {
		using T = std::decay_t<decltype(content)>;
		if (T::kType == Wsc::kType) return;  // any octets
		const auto whole = content.encode();
		for (std::size_t length = 0; length < whole.size(); ++length) {
			// These are complete by themselves at some shorter lengths.
			if (T::kType == ClientCapability::kType && length >= 1) continue;
			if (T::kType == SteeringBtmReport::kType && length == 13) continue;
			if (T::kType == Non1905Neighbors::kType && length >= 6 && length % 6 == 0) continue;
			if (T::kType == Neighbors1905::kType && length >= 6 && (length - 6) % 7 == 0) continue;
			if (T::kType == TxLinkMetric::kType && length >= 12 && (length - 12) % 29 == 0) continue;
			if (T::kType == RxLinkMetric::kType && length >= 12 && (length - 12) % 23 == 0) continue;
			EXPECT_FALSE(T::decode(ByteView{whole}.first(length))) << name << " cut to " << length;
		}
		if (T::kType == ClientCapability::kType) return;
		auto longer = whole;
		longer.push_back(0);
		EXPECT_FALSE(T::decode(longer)) << name;
	});
}

TEST(Tlv, RandomMutationsNeverCrashAndStayConsistent) {
	std::mt19937 random{1905};
	std::size_t accepted{0};
	each([&](const char* name, const auto& content) {
		using T = std::decay_t<decltype(content)>;
		const auto original = content.encode();
		for (int i = 0; i < 6000; ++i) {
			auto octets = original;
			for (auto changes = 1 + random() % 4; changes > 0; --changes) {
				const auto at = random() % (octets.size() + 1);
				switch (random() % 4) {
					case 0:
						octets.insert(octets.begin() + static_cast<std::ptrdiff_t>(at), static_cast<std::uint8_t>(random()));
						break;
					case 1:
						octets.resize(at);
						break;
					default:
						if (at < octets.size()) octets[at] = static_cast<std::uint8_t>(random());
				}
			}
			const auto decoded = T::decode(octets);
			if (!decoded) continue;
			++accepted;
			const auto again = T::decode(decoded->encode());
			ASSERT_TRUE(again) << name;
			ASSERT_EQ(*again, *decoded) << name;
		}
	});
	EXPECT_GT(accepted, 10000U);
}

TEST(Tlv, CountsAreCappedInsteadOfWrapping) {
	const ApMetricQuery many{std::vector<MacAddr>(300, mac(4))};
	const auto octets = many.encode();
	EXPECT_EQ(octets.size(), 1 + 255 * 6U);
	EXPECT_EQ(ApMetricQuery::decode(octets)->bssids.size(), 255U);

	const BeaconMetricsQuery query{mac(1), 0, 255, mac(2), 0, "", {{81, Bytes(300, 1)}}, Bytes(300, 1)};
	const auto decoded = BeaconMetricsQuery::decode(query.encode());
	ASSERT_TRUE(decoded);
	EXPECT_EQ(decoded->reports[0].channels.size(), 254U);
	EXPECT_EQ(decoded->element_ids.size(), 255U);

	Non1905Neighbors neighbors{mac(1), std::vector<MacAddr>(20000, mac(4))};
	EXPECT_LE(neighbors.encode().size(), 0xFFFFU);
	EXPECT_TRUE(Non1905Neighbors::decode(neighbors.encode()));

	// Nested lists that are legal one by one but too long together.
	OperationalBss::Radio radio{mac(3), std::vector<OperationalBss::Bss>(255, {mac(4), std::string(32, 'x')})};
	const OperationalBss bss{std::vector<OperationalBss::Radio>(255, radio)};
	EXPECT_LE(bss.encode().size(), 0xFFFFU);
	EXPECT_TRUE(OperationalBss::decode(bss.encode()));
	const AssociatedClients clients{{{mac(4), std::vector<AssociatedClients::Client>(70000)}}};
	ASSERT_TRUE(AssociatedClients::decode(clients.encode()));
	EXPECT_EQ(AssociatedClients::decode(clients.encode())->bss.at(0).clients.size(), 8000U);
	const BeaconMetricsQuery reports{mac(1), 0, 255, mac(2), 0, "", std::vector<BeaconMetricsQuery::ChannelReport>(255, {81, Bytes(254, 1)}), Bytes(255, 1)};
	EXPECT_LE(reports.encode().size(), 0xFFFFU);
	EXPECT_TRUE(BeaconMetricsQuery::decode(reports.encode()));
}

TEST(Tlv, SsidUpTo32OfAnyOctets) {
	const std::string odd{"\0\n\xFF\"", 4};
	const OperationalBss bss{{{mac(3), {{mac(4), odd}}}}};
	EXPECT_EQ(OperationalBss::decode(bss.encode()), bss);
	for (const std::uint8_t length : {std::uint8_t{32}, std::uint8_t{33}}) {
		const auto octets = Writer{}.u8(1).mac(mac(3)).u8(1).mac(mac(4)).u8(length).bytes(Bytes(length, 'a')).take();
		EXPECT_EQ(OperationalBss::decode(octets).has_value(), length == 32);
		const auto query = Writer{}.mac(mac(3)).u8(0).u8(0).mac(mac(4)).u8(0).u8(length).bytes(Bytes(length, 'a')).u8(0).u8(0).take();
		EXPECT_EQ(BeaconMetricsQuery::decode(query).has_value(), length == 32);
	}
}

TEST(Tlv, ToleratedVariants) {
	// "All neighbours" with an address, as some devices send it.
	EXPECT_EQ(LinkMetricQuery::decode(Bytes{0, M(7), 1}), (LinkMetricQuery{std::nullopt, 1}));
	// A target although the client refused.
	EXPECT_EQ(SteeringBtmReport::decode(Bytes{M(4), M(20), 6, M(9)}), (SteeringBtmReport{mac(4), mac(20), 6, std::nullopt}));
	EXPECT_FALSE(SteeringBtmReport::decode(Bytes{M(4), M(20), 0, 1, 2, 3}));
	// Unknown services.
	EXPECT_EQ(SupportedService::decode(Bytes{3, 1, 7, 0xA0}), (SupportedService{false, true}));
	EXPECT_FALSE(BeaconMetricsQuery::decode(Bytes{M(20), 115, 255, M(9), 1, 0, 1, 0, 0}));
}

TEST(Tlv, EspIsFilledInAndChecked) {
	const auto metrics = ApMetrics::decode(ApMetrics{mac(4), 1, 2, {}}.encode());
	ASSERT_TRUE(metrics);
	ASSERT_EQ(metrics->esp.size(), 4U);
	EXPECT_EQ(metrics->esp[0], 0x80);
	EXPECT_EQ((ApMetrics{mac(4), 1, 2, {0xF0, 1}}.encode().size()), 13U);
	EXPECT_FALSE(ApMetrics::decode(Bytes{M(4), 1, 0, 2, 0xF0, 1, 2, 3, 4, 5, 6}));
	EXPECT_FALSE(ApMetrics::decode(Bytes{M(4), 1, 0, 2, 0x80, 1, 2}));
	EXPECT_TRUE(ApMetrics::decode(Bytes{M(4), 1, 0, 2, 0x80, 1, 2, 3}));
}

TEST(BeaconReport, ReadsOnlyRealMeasurements) {
	const auto report = parse_beacon_report(beacon_element());
	ASSERT_TRUE(report);
	EXPECT_EQ(report->op_class, 115);
	EXPECT_EQ(report->channel, 36);
	EXPECT_EQ(report->rcpi, 120);
	EXPECT_EQ(report->bssid, mac(9));

	const auto whole = beacon_element();
	for (std::size_t length = 0; length < whole.size(); ++length) {
		auto cut = Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
		EXPECT_FALSE(parse_beacon_report(cut));
		if (length < 2) continue;
		cut[1] = static_cast<std::uint8_t>(length - 2);
		EXPECT_FALSE(parse_beacon_report(cut));
	}
	EXPECT_FALSE(parse_beacon_report(beacon_element(255)));  // not measured
	auto refused = whole;
	refused[3] = 4;
	EXPECT_FALSE(parse_beacon_report(refused));
	auto other = whole;
	other[4] = 4;
	EXPECT_FALSE(parse_beacon_report(other));
	auto with_subelement = whole;
	with_subelement.insert(with_subelement.end(), {1, 1, 0});
	with_subelement[1] = 32;
	EXPECT_TRUE(parse_beacon_report(with_subelement));
}

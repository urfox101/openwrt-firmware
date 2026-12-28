#include <gtest/gtest.h>

#include "stations.hpp"

namespace mesh::mtwifi {
namespace {

using namespace std::chrono_literals;
const MacAddr kStation{{2, 0, 0, 0, 0, 1}};
const MacAddr kNetwork{{2, 0, 0, 0, 1, 0}};
const MacAddr kOther{{2, 0, 0, 0, 2, 0}};
const Time kStart{1000s};

StationInfo station(std::uint32_t seconds, std::uint64_t tx, const MacAddr& bssid = kNetwork) {
	StationInfo info;
	info.mac = kStation;
	info.bssid = bssid;
	info.connected_seconds = seconds;
	info.tx_bytes = tx;
	info.rx_bytes = tx / 2;
	return info;
}

void round(StationTable& table, const StationInfo& info, Time now) {
	table.begin(now);
	table.update(info, now);
	table.end();
}

TEST(Stations, CountersGoPast32Bits) {
	StationTable table;
	round(table, station(10, 0xFFFFFF00), kStart);
	round(table, station(13, 0x100), kStart + 3s);
	EXPECT_EQ(table.list()[0].tx_bytes, 0x100000100U);
	round(table, station(16, 0xFFFFFFFF), kStart + 6s);
	round(table, station(19, 5), kStart + 9s);
	EXPECT_EQ(table.list()[0].tx_bytes, 0x200000005U);
}

TEST(Stations, SecondsGoPast16Bits) {
	StationTable table;
	round(table, station(0xFFFE, 100), kStart);
	round(table, station(1, 200), kStart + 3s);
	EXPECT_EQ(table.list()[0].connected_seconds, 0x10001U);
	EXPECT_EQ(table.list()[0].tx_bytes, 200U);
}

TEST(Stations, NewAssociationStartsAgain) {
	StationTable table;
	round(table, station(500, 5000), kStart);
	round(table, station(2, 70), kStart + 3s);
	EXPECT_EQ(table.list()[0].connected_seconds, 2U);
	EXPECT_EQ(table.list()[0].tx_bytes, 70U);
}

TEST(Stations, ListReportsMissedEvents) {
	StationTable table;
	table.begin(kStart);
	table.update(station(1, 1), kStart);
	auto news = table.end();
	ASSERT_EQ(news.size(), 1U);
	EXPECT_EQ(std::get<StationJoined>(news[0]).bssid, kNetwork);
	table.begin(kStart + 3s);
	news = table.end();
	ASSERT_EQ(news.size(), 1U);
	EXPECT_EQ(std::get<StationLeft>(news[0]).station, kStation);
	EXPECT_TRUE(table.list().empty());
}

TEST(Stations, JoinedDuringAListStays) {
	StationTable table;
	table.begin(kStart);
	table.joined(station(0, 0), kStart + 1s);
	EXPECT_TRUE(table.end().empty());
	EXPECT_TRUE(table.contains(kStation, kNetwork));
}

TEST(Stations, CancelledListRemovesNobody) {
	StationTable table;
	table.joined(station(0, 0), kStart);
	table.begin(kStart + 3s);
	table.cancel();
	EXPECT_TRUE(table.end().empty());
	EXPECT_TRUE(table.contains(kStation, kNetwork));
}

TEST(Stations, NewestNetworkWins) {
	StationTable table;
	table.joined(station(0, 0, kOther), kStart);
	table.joined(station(0, 0, kNetwork), kStart + 5s);
	EXPECT_EQ(*table.bssid_of(kStation), kNetwork);
	table.joined(station(1, 0, kOther), kStart + 9s);
	EXPECT_EQ(*table.bssid_of(kStation), kOther);
	EXPECT_EQ(table.bssid_of(kOther), nullptr);
}

TEST(Stations, Capped) {
	StationTable table;
	table.begin(kStart);
	for (unsigned i{0}; i < 1000; ++i) {
		auto info = station(1, 1);
		info.mac.octets[4] = static_cast<std::uint8_t>(i >> 8U);
		info.mac.octets[5] = static_cast<std::uint8_t>(i);
		table.update(info, kStart);
	}
	EXPECT_EQ(table.list().size(), StationTable::kMaxStations);
}

TEST(Blocks, ExpireAndAreCapped) {
	BlockList list;
	EXPECT_TRUE(list.add(kStation, kNetwork, kStart + 10s));
	EXPECT_TRUE(list.add(kStation, kNetwork, kStart + 20s));
	EXPECT_EQ(list.entries().size(), 1U);
	EXPECT_TRUE(list.take_expired(kStart + 10s).empty());
	EXPECT_EQ(list.take_expired(kStart + 20s).size(), 1U);
	EXPECT_FALSE(list.remove(kStation, kNetwork));
	for (unsigned i{0}; i < BlockList::kMaxEntries; ++i) EXPECT_TRUE(list.add(MacAddr{{2, 0, 0, 0, 0, static_cast<std::uint8_t>(i)}}, kNetwork, kStart));
	EXPECT_FALSE(list.add(kStation, kOther, kStart));
}

Bytes element(std::size_t size) {
	Bytes out(size, 7);
	out[0] = 39;
	out[1] = static_cast<std::uint8_t>(size - 2);
	return out;
}

TEST(BeaconReportPieces, AreJoinedAcrossFrames) {
	BeaconCollector collector;
	const auto large = element(230);
	collector.add({kStation, false, Bytes(large.begin(), large.begin() + 200)}, kStart);
	collector.add({kStation, true, Bytes(large.begin() + 200, large.end())}, kStart);
	collector.end(kStation, kStart);
	EXPECT_TRUE(collector.take_finished(kStart + 100ms).empty());
	collector.add({kStation, true, element(31)}, kStart + 100ms);
	collector.end(kStation, kStart + 100ms);
	const auto reports = collector.take_finished(kStart + 400ms);
	ASSERT_EQ(reports.size(), 1U);
	EXPECT_EQ(reports[0].elements, (std::vector<Bytes>{large, element(31)}));
	EXPECT_TRUE(collector.take_finished(kStart + 10s).empty());
}

TEST(BeaconReportPieces, DamageAndFloodsAreBounded) {
	BeaconCollector collector;
	auto wrong = element(20);
	wrong[1] = 5;
	collector.add({kStation, true, wrong}, kStart);
	for (int i{0}; i < 1000; ++i) collector.add({kStation, false, Bytes(200, 39)}, kStart);
	for (int i{0}; i < 1000; ++i) collector.add({kStation, true, element(20)}, kStart);
	for (unsigned i{0}; i < 1000; ++i) collector.end(MacAddr{{2, 1, 0, 0, static_cast<std::uint8_t>(i >> 8U), static_cast<std::uint8_t>(i)}}, kStart);
	const auto reports = collector.take_finished(kStart + 5s);
	EXPECT_EQ(reports.size(), BeaconCollector::kMaxStations);
	EXPECT_LE(reports[0].elements.size(), BeaconCollector::kMaxElements);
}

}  // namespace
}  // namespace mesh::mtwifi

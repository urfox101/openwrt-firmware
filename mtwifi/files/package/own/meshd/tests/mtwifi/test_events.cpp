#include <gtest/gtest.h>

#include <random>

#include "events.hpp"
#include "netlink_builder.hpp"

namespace mesh::mtwifi {
namespace {

using namespace mesh::test;

template <typename T>
T only(const std::vector<DriverEvent>& events) {
	EXPECT_EQ(events.size(), 1U);
	if (events.size() != 1 || !std::holds_alternative<T>(events[0])) {
		ADD_FAILURE() << "unexpected event";
		return {};
	}
	return std::get<T>(events[0]);
}

TEST(Events, StationAnswer) {
	const auto report = only<StationReport>(parse_netlink(wapp_event(6, 12, client_info({}))));
	EXPECT_EQ(report.kind, StationReport::Kind::answer);
	EXPECT_EQ(report.ifindex, 12U);
	EXPECT_TRUE(report.connected);
	EXPECT_EQ(report.info.mac, kPhone);
	EXPECT_EQ(report.info.connected_seconds, 60U);
	EXPECT_EQ(report.info.signal_dbm, -61);
	EXPECT_EQ(report.info.downlink_mbps, 866U);
	EXPECT_EQ(report.info.uplink_mbps, 433U);
	EXPECT_EQ(report.info.tx_bytes, 1000U);
	EXPECT_EQ(report.info.rx_bytes, 2000U);
	EXPECT_EQ(report.info.tx_packets, 10U);
	EXPECT_EQ(report.info.rx_packets, 20U);
	EXPECT_TRUE(report.info.supports_btm);
	EXPECT_FALSE(report.info.supports_beacon);
	EXPECT_TRUE(only<StationReport>(parse_netlink(wapp_event(6, 12, client_info({.measures = true})))).info.supports_beacon);
	EXPECT_FALSE(report.info.is_backhaul);
}

TEST(Events, LeaveUsesOnlyWhatIsFilledIn) {
	const auto report = only<StationReport>(parse_netlink(wapp_event(9, 12, client_info({.four_address = true}))));
	EXPECT_EQ(report.kind, StationReport::Kind::left);
	EXPECT_EQ(report.reason, 8);
	EXPECT_TRUE(report.info.is_backhaul);
	EXPECT_EQ(report.info.tx_bytes, 0U);
}

TEST(Events, OtherDriverEvents) {
	EXPECT_EQ(only<UtilizationReport>(parse_netlink(wapp_event(15, 3, {77}))).value, 77);
	only<StationListEnd>(parse_netlink(wapp_event(7, 3, {})));
	EXPECT_EQ(only<ChannelReport>(parse_netlink(wapp_event(26, 0, {3, 0, 0, 0, 44, 115}))).channel, 44);
	const auto uplink = only<UplinkReport>(parse_netlink(wapp_event(28, 0, {14, 0, 0, 0, 1, 0, 0, 0, 0, 1})));
	EXPECT_TRUE(uplink.connected);
	EXPECT_EQ(uplink.ifindex, 14U);
	EXPECT_EQ(only<StationReport>(parse_netlink(wapp_event(17, 14, client_info({.four_address = true})))).kind, StationReport::Kind::uplink);
	EXPECT_TRUE(parse_netlink(wapp_event(10, 3, Bytes(209, 1))).empty());  // probe requests are ignored
}

TEST(Events, BeaconReportPieces) {
	Bytes body(209, 0);
	std::copy(kPhone.octets.begin(), kPhone.octets.end(), body.begin());
	body[6] = 1;
	put16(body, 7, 3);
	body[9] = 39;
	body[10] = 1;
	body[11] = 9;
	const auto fragment = only<BeaconFragment>(parse_netlink(wapp_event(20, 3, body)));
	EXPECT_EQ(fragment.station, kPhone);
	EXPECT_TRUE(fragment.last);
	EXPECT_EQ(fragment.data, (Bytes{39, 1, 9}));
	put16(body, 7, 201);
	EXPECT_TRUE(parse_netlink(wapp_event(20, 3, body)).empty());
}

Bytes btm_response(const Bytes& data, std::uint32_t claimed) {
	Bytes body;
	le32(body, 5);
	append(body, Bytes(kPhone.octets.begin(), kPhone.octets.end()));
	le32(body, claimed);
	append(body, data);
	return custom_event(0x093A, body);
}

TEST(Events, BtmResponse) {
	auto answer = only<BtmAnswer>(parse_netlink(btm_response({0, 0, 1, 2, 3, 4, 5, 6}, 8)));
	EXPECT_EQ(answer.ifindex, 5U);
	EXPECT_EQ(answer.station, kPhone);
	EXPECT_EQ(answer.status, 0);
	EXPECT_EQ(answer.target, (MacAddr{{1, 2, 3, 4, 5, 6}}));
	answer = only<BtmAnswer>(parse_netlink(btm_response({6, 0}, 2)));
	EXPECT_EQ(answer.status, 6);
	EXPECT_FALSE(answer.target);
	// One byte is the driver saying that nobody answered; a wrong length is damage.
	EXPECT_TRUE(parse_netlink(btm_response({9}, 1)).empty());
	EXPECT_TRUE(parse_netlink(btm_response({0, 0}, 200)).empty());
}

TEST(Events, Interfaces) {
	auto event = only<LinkEvent>(parse_netlink(link_message(7, 1, name_attribute("rax0"))));
	EXPECT_EQ(event.name, "rax0");
	EXPECT_EQ(event.ifindex, 7U);
	EXPECT_TRUE(event.up);
	event = only<LinkEvent>(parse_netlink(link_message(7, 1, name_attribute("rax0"), 17)));
	EXPECT_FALSE(event.up);
	EXPECT_TRUE(event.gone);
}

TEST(Events, SeveralMessagesInOneDatagram) {
	auto data = wapp_event(6, 12, client_info({}));
	append(data, wapp_event(7, 12, {}));
	append(data, link_message(7, 0, name_attribute("ra0")));
	const auto events = parse_netlink(data);
	ASSERT_EQ(events.size(), 3U);
	EXPECT_TRUE(std::holds_alternative<StationReport>(events[0]));
	EXPECT_TRUE(std::holds_alternative<StationListEnd>(events[1]));
	EXPECT_TRUE(std::holds_alternative<LinkEvent>(events[2]));
}

TEST(Events, TruncatedAtEveryLength) {
	for (const auto& whole : {wapp_event(6, 12, client_info({})), btm_response({0, 0, 1, 2, 3, 4, 5, 6}, 8), link_message(7, 1, name_attribute("rax0"))}) {
		for (std::size_t length{0}; length < whole.size(); ++length) {
			// A copy of exactly that size, so that a sanitizer sees reads past it.
			const Bytes part(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
			EXPECT_TRUE(parse_netlink(part).empty()) << length;
		}
	}
	// A short event in a message that is complete by itself.
	EXPECT_TRUE(parse_netlink(custom_event(0x0647, Bytes(247, 6))).empty());
}

TEST(Events, GarbageDoesNoHarm) {
	std::mt19937 random{1};
	const auto whole = wapp_event(20, 12, Bytes(209, 1));
	for (int round{0}; round < 20000; ++round) {
		auto data = whole;
		for (int i{0}; i < 4; ++i) data[random() % (round % 2 == 0 ? 60 : data.size())] = static_cast<std::uint8_t>(random());
		EXPECT_LT(parse_netlink(data).size(), 100U);
	}
	for (int round{0}; round < 2000; ++round) {
		Bytes data(random() % 300);
		for (auto& octet : data) octet = static_cast<std::uint8_t>(random());
		(void)parse_netlink(data);
	}
}

}  // namespace
}  // namespace mesh::mtwifi

#include <gtest/gtest.h>

#include "platform/port_table.hpp"

using namespace mesh;
using namespace mesh::platform;

namespace {
MacAddr mac(const char* text) { return *MacAddr::parse(text); }
const MacAddr kOwn{mac("40:00:00:00:00:01")};
const MacAddr kPeer{mac("40:00:00:00:00:02")};
InterfaceFacts wired(const char* name, int index, bool up = true, int speed = 1000) { return {name, index, kOwn, up, false, speed}; }
InterfaceFacts radio(const char* name, int index) { return {name, index, kOwn, true, true, 0}; }
}  // namespace

TEST(PortTable, WiredMediaTypes) {
	EXPECT_EQ(wired_media_type(1000), 0x0001);
	EXPECT_EQ(wired_media_type(2500), 0x0001);
	EXPECT_EQ(wired_media_type(100), 0x0000);
	EXPECT_EQ(wired_media_type(10), 0x0000);
	EXPECT_EQ(wired_media_type(0), 0xFFFF);
	EXPECT_EQ(wired_media_type(-1), 0xFFFF);
}

TEST(PortTable, WirelessMediaTypes) {
	WirelessDetails d;
	EXPECT_EQ(wireless_media_type(d), 0x0101);
	d.ht = true;
	EXPECT_EQ(wireless_media_type(d), 0x0103);
	d.band = Band::ghz5;
	EXPECT_EQ(wireless_media_type(d), 0x0104);
	d.vht = true;
	EXPECT_EQ(wireless_media_type(d), 0x0105);
	d.he = true;
	EXPECT_EQ(wireless_media_type(d), 0x0108);
	d.band = Band::ghz2;
	EXPECT_EQ(wireless_media_type(d), 0x0108);
}

TEST(PortTable, Names) {
	for (const auto* name : {"ra0", "rax12", "apcli0", "apclix0"}) EXPECT_TRUE(wireless_name(name)) << name;
	for (const auto* name : {"lan1", "eth1", "ra", "rax", "radio0", "apcli", "raindrop"}) EXPECT_FALSE(wireless_name(name)) << name;
	EXPECT_TRUE(station_name("apclix0"));
	EXPECT_FALSE(station_name("rax0"));
}

TEST(PortTable, PortsAreUpAndDescribed) {
	WirelessDetails details;
	details.bssid = kPeer;
	details.station = true;
	details.channel = 36;
	details.band = Band::ghz5;
	details.he = true;
	const auto ports = make_ports({wired("lan2", 3, false), wired("lan1", 2), radio("rax0", 5), radio("apclix0", 6)}, {{"apclix0", details}});
	ASSERT_EQ(ports.size(), 3U);
	EXPECT_EQ(ports[0], (Port{"apclix0", kOwn, 0x0108, true, kPeer, true, 36}));
	EXPECT_EQ(ports[1], (Port{"lan1", kOwn, 0x0001, false, {}, false, 0}));
	EXPECT_EQ(ports[2], (Port{"rax0", kOwn, 0xFFFF, true, kOwn, false, 0}));
}

TEST(PortTable, SocketsFollowTheBridge) {
	const auto same = plan_sockets({{"lan1", 2}}, {wired("lan1", 2)});
	EXPECT_TRUE(same.close.empty());
	EXPECT_TRUE(same.open.empty());
	const auto changes = plan_sockets({{"lan1", 2}, {"rax0", 5}, {"gone", 9}}, {wired("lan1", 2), radio("rax0", 12), wired("lan2", 3)});
	EXPECT_EQ(changes.close, (std::vector<std::string>{"gone", "rax0"}));
	ASSERT_EQ(changes.open.size(), 2U);
	EXPECT_EQ(changes.open[0].name, "rax0");
	EXPECT_EQ(changes.open[1].name, "lan2");
}

TEST(PortTable, SocketCountIsLimited) {
	std::vector<InterfaceFacts> many;
	for (int i{0}; i < 100; ++i) many.push_back(wired(("p" + std::to_string(i)).c_str(), i + 1));
	EXPECT_EQ(plan_sockets({}, many).open.size(), kMaxPorts);
	EXPECT_EQ(make_ports(many, {}).size(), kMaxPorts);
}

TEST(PortTable, NewCable) {
	const std::vector none{wired("lan1", 2, false), wired("lan2", 3)};
	EXPECT_FALSE(new_cable(none, none));
	EXPECT_TRUE(new_cable(none, {wired("lan1", 2), wired("lan2", 3)}));
	EXPECT_FALSE(new_cable(none, {wired("lan1", 2, false), wired("lan2", 3, false)}));
	EXPECT_FALSE(new_cable(none, {radio("rax0", 7)}));
	EXPECT_TRUE(new_cable({}, {wired("eth1", 9)}));
	EXPECT_TRUE(new_cable(none, {wired("lan2", 33)}));
}

TEST(Frames, RoundTrip) {
	const Bytes payload{1, 2, 3};
	const auto data = encode_frame(kMulticast1905, kPeer, kEtherType1905, payload);
	ASSERT_EQ(data.size(), 17U);
	const auto frame = decode_frame("lan1", data, {kOwn});
	ASSERT_TRUE(frame);
	EXPECT_EQ(frame->port, "lan1");
	EXPECT_EQ(frame->source, kPeer);
	EXPECT_EQ(frame->destination, kMulticast1905);
	EXPECT_EQ(frame->ether_type, kEtherType1905);
	EXPECT_EQ(frame->payload, payload);
	EXPECT_TRUE(decode_frame("lan1", encode_frame(kOwn, kPeer, kEtherType1905, payload), {kOwn}));
	EXPECT_TRUE(decode_frame("lan1", encode_frame(kMulticastLldp, kPeer, kEtherTypeLldp, payload), {kOwn}));
}

TEST(Frames, OnlyWhatIsForUs) {
	const Bytes payload{1};
	const auto refused = [&](const MacAddr& to, const MacAddr& from, std::uint16_t type) {
		Writer writer;
		writer.mac(to).mac(from).u16(type).bytes(payload);
		return !decode_frame("lan1", writer.data(), {kOwn});
	};
	EXPECT_TRUE(refused(kMulticast1905, kOwn, kEtherType1905)) << "our own frame came back";
	EXPECT_TRUE(refused(mac("40:00:00:00:00:03"), kPeer, kEtherType1905)) << "passes through to another device";
	EXPECT_TRUE(refused(mac("ff:ff:ff:ff:ff:ff"), kPeer, kEtherType1905));
	EXPECT_TRUE(refused(kMulticastLldp, kPeer, kEtherType1905));
	EXPECT_TRUE(refused(kOwn, kPeer, kEtherTypeLldp));
	EXPECT_TRUE(refused(kMulticast1905, kPeer, 0x0800));
	EXPECT_TRUE(refused(kMulticast1905, kMulticast1905, kEtherType1905));
	EXPECT_TRUE(refused(kMulticast1905, {}, kEtherType1905));
}

TEST(Frames, Lengths) {
	const Bytes full(kMaxPayload, 7);
	const auto data = encode_frame(kOwn, kPeer, kEtherType1905, full);
	ASSERT_EQ(data.size(), kEthernetHeader + kMaxPayload);
	EXPECT_TRUE(decode_frame("x", data, {kOwn}));
	Bytes longer{data};
	longer.push_back(0);
	EXPECT_FALSE(decode_frame("x", longer, {kOwn}));
	for (std::size_t n{0}; n < kEthernetHeader; ++n) EXPECT_FALSE(decode_frame("x", ByteView{data}.first(n), {kOwn}));
	EXPECT_TRUE(encode_frame(kOwn, kPeer, kEtherType1905, Bytes(kMaxPayload + 1)).empty());
	EXPECT_TRUE(encode_frame(kOwn, kPeer, kEtherType1905, {}).empty());
	EXPECT_TRUE(encode_frame(kOwn, kPeer, 0x0800, full).empty());
	EXPECT_TRUE(encode_frame(kOwn, {}, kEtherType1905, full).empty());
}

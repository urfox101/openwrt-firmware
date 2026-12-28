// Runs in a network namespace of its own, so it needs root. Set
// MESHD_REQUIRE_NETNS=1 to make a missing permission an error.
#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <sched.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cstdlib>
#include <thread>

#include "mesh/platform.hpp"
#include "platform/bridge_guard.hpp"
#include "platform/netlink.hpp"
#include "platform/port_table.hpp"
#include "platform/process.hpp"
#include "platform/system.hpp"

using namespace mesh;
using namespace mesh::platform;
using namespace std::chrono_literals;

namespace {

const MacAddr kPeerA{{0x02, 0, 0, 0, 0, 0xA1}};
const MacAddr kPeerB{{0x02, 0, 0, 0, 0, 0xB1}};
const MacAddr kAlMac{{0x02, 0, 0, 0, 0, 0xEE}};

bool ip(std::vector<std::string> arguments) {
	const auto* program = ::access("/usr/sbin/ip", X_OK) == 0 ? "/usr/sbin/ip" : "/sbin/ip";
	arguments.insert(arguments.begin(), program);
	auto process = Process::start(arguments, {});
	return process && process->wait(5s) == 0;
}

bool make_cable(const std::string& ours, const std::string& theirs) {
	return ip({"link", "add", ours, "type", "veth", "peer", "name", theirs}) && ip({"link", "set", theirs, "up"}) && ip({"link", "set", ours, "up"});
}

// The device at the far end of a cable.
class Peer {
public:
	explicit Peer(const std::string& name)
	    : index_{static_cast<int>(::if_nametoindex(name.c_str()))}, fd_{::socket(AF_PACKET, SOCK_RAW | SOCK_NONBLOCK, htons(3))} {
		sockaddr_ll address{};
		address.sll_family = AF_PACKET;
		address.sll_protocol = htons(3);
		address.sll_ifindex = index_;
		EXPECT_EQ(::bind(fd_.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address), 0);
	}
	void send(const Bytes& frame) const {
		sockaddr_ll address{};
		address.sll_family = AF_PACKET;
		address.sll_ifindex = index_;
		address.sll_halen = 6;
		EXPECT_EQ(::sendto(fd_.get(), frame.data(), frame.size(), 0, reinterpret_cast<const sockaddr*>(&address), sizeof address),
		          static_cast<ssize_t>(frame.size()));
	}
	// 1905 and LLDP frames that came in.
	std::vector<Bytes> received() const {
		std::vector<Bytes> frames;
		std::array<std::uint8_t, 2048> buffer;
		sockaddr_ll sender{};
		socklen_t length{sizeof sender};
		ssize_t size{0};
		while ((size = ::recvfrom(fd_.get(), buffer.data(), buffer.size(), 0, reinterpret_cast<sockaddr*>(&sender), &length)) > 0) {
			const Bytes frame(buffer.begin(), buffer.begin() + size);
			const bool wanted{size > 14 && ((frame[12] == 0x89 && frame[13] == 0x3A) || (frame[12] == 0x88 && frame[13] == 0xCC))};
			if (wanted && sender.sll_pkttype != PACKET_OUTGOING) frames.push_back(frame);
			length = sizeof sender;
		}
		return frames;
	}

private:
	int index_;
	UniqueFd fd_;
};

Bytes frame_to(const MacAddr& to, const MacAddr& from, std::uint16_t type = kEtherType1905) { return encode_frame(to, from, type, Bytes(46, 0x5A)); }

MacAddr source_of(const Bytes& frame) {
	Reader reader{ByteView{frame}.subspan(6)};
	return reader.mac();
}

class TransportTest : public testing::Test {
protected:
	void SetUp() override {
		// sysfs shows the namespace it was mounted in.
		if (::unshare(CLONE_NEWNET | CLONE_NEWNS) != 0 || ::mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr) != 0 ||
		    ::mount("sysfs", "/sys", "sysfs", 0, nullptr) != 0) {
			if (std::getenv("MESHD_REQUIRE_NETNS") != nullptr) FAIL() << "no permission for a network namespace";
			GTEST_SKIP() << "needs root";
		}
		ASSERT_TRUE(ip({"link", "add", "br-lan", "type", "bridge", "forward_delay", "0", "mcast_snooping", "0"}));
		ASSERT_TRUE(make_cable("lan1", "peer1"));
		ASSERT_TRUE(make_cable("lan2", "peer2"));
		ASSERT_TRUE(make_cable("wan", "peer3"));
		ASSERT_TRUE(ip({"link", "set", "lan1", "master", "br-lan"}));
		ASSERT_TRUE(ip({"link", "set", "lan2", "master", "br-lan"}));
		ASSERT_TRUE(ip({"link", "set", "br-lan", "up"}));
		for (int i{0}; i < 100 && !(forwarding("lan1") && forwarding("lan2")); ++i) std::this_thread::sleep_for(50ms);
		ASSERT_TRUE(forwarding("lan1") && forwarding("lan2"));

		transport = std::make_unique<BridgeTransport>(loop, BridgeTransport::Options{"br-lan", kAlMac});
		transport->on_frame([this](const Frame& frame, Time) { frames.push_back(frame); });
		loop.on_tick([this](Time now) {
			transport->tick(now);
			if (--ticks_left <= 0) loop.stop(0);
		});
		transport->refresh(Clock::now());
	}
	void TearDown() override { ::umount("/sys"); }

	static bool forwarding(const std::string& port) { return read_line("/sys/class/net/br-lan/brif/" + port + "/state") == "3"; }
	void run_a_moment() {
		ticks_left = 2;
		loop.run();
	}
	std::vector<std::string> port_names() const {
		std::vector<std::string> names;
		for (const auto& port : transport->ports()) names.push_back(port.name);
		return names;
	}

	int ticks_left{0};
	EventLoop loop;
	std::unique_ptr<BridgeTransport> transport;
	std::vector<Frame> frames;
};

}  // namespace

TEST_F(TransportTest, OnlyBridgePorts) {
	EXPECT_EQ(port_names(), (std::vector<std::string>{"lan1", "lan2"}));
	const Peer lan{"peer1"}, wan{"peer3"};
	wan.send(frame_to(kMulticast1905, kPeerB));
	lan.send(frame_to(kMulticast1905, kPeerA));
	lan.send(frame_to(kMulticastLldp, kPeerA, kEtherTypeLldp));
	run_a_moment();
	ASSERT_EQ(frames.size(), 2U);
	EXPECT_EQ(frames[0].port, "lan1");
	EXPECT_EQ(frames[0].source, kPeerA);
	EXPECT_EQ(frames[0].ether_type, kEtherType1905);
	EXPECT_EQ(frames[1].ether_type, kEtherTypeLldp);
	EXPECT_FALSE(transport->send("wan", kMulticast1905, kEtherType1905, Bytes(46)));
}

TEST_F(TransportTest, UnicastForUsOnly) {
	const Peer peer{"peer1"};
	peer.send(frame_to(interface_mac("br-lan"), kPeerA));
	peer.send(frame_to(interface_mac("lan2"), kPeerA));
	peer.send(frame_to(kAlMac, kPeerA));
	peer.send(frame_to(kPeerB, kPeerA));
	run_a_moment();
	EXPECT_EQ(frames.size(), 3U);
}

TEST_F(TransportTest, TaggedFramesBelongToAnotherNetwork) {
	auto tagged = frame_to(kMulticast1905, kPeerA);
	const std::array<std::uint8_t, 4> tag{0x81, 0x00, 0x00, 0x05};
	tagged.insert(tagged.begin() + 12, tag.begin(), tag.end());
	Peer{"peer1"}.send(tagged);
	run_a_moment();
	EXPECT_TRUE(frames.empty());
}

TEST_F(TransportTest, MulticastLeavesByOnePort) {
	const Peer one{"peer1"}, two{"peer2"};
	EXPECT_TRUE(transport->send("lan1", kMulticast1905, kEtherType1905, Bytes(46, 1)));
	EXPECT_FALSE(transport->send("", kMulticast1905, kEtherType1905, Bytes(46, 1)));
	run_a_moment();
	const auto got = one.received();
	ASSERT_EQ(got.size(), 1U);
	EXPECT_EQ(source_of(got[0]), interface_mac("lan1"));
	EXPECT_TRUE(two.received().empty());
	EXPECT_TRUE(frames.empty()) << "our own frames must not come back";
}

TEST_F(TransportTest, UnicastFollowsTheBridge) {
	const Peer one{"peer1"}, two{"peer2"};
	two.send(frame_to(kMulticast1905, kPeerB));  // the bridge learns the address
	run_a_moment();
	(void)one.received();
	EXPECT_TRUE(transport->send("", kPeerB, kEtherType1905, Bytes(46, 1)));
	run_a_moment();
	const auto got = two.received();
	ASSERT_EQ(got.size(), 1U);
	EXPECT_EQ(source_of(got[0]), kAlMac);
	EXPECT_TRUE(one.received().empty());
	EXPECT_TRUE(transport->send("lan2", kPeerB, kEtherType1905, Bytes(46, 1)));
	run_a_moment();
	const auto direct = two.received();
	ASSERT_EQ(direct.size(), 1U);
	EXPECT_EQ(source_of(direct[0]), interface_mac("lan2"));
}

// With a single port the kernel takes it out of promiscuous mode.
TEST_F(TransportTest, AlMacArrivesOnTheOnlyPort) {
	ASSERT_TRUE(ip({"link", "del", "lan2"}));
	run_a_moment();
	Peer{"peer1"}.send(frame_to(kAlMac, kPeerA));
	run_a_moment();
	EXPECT_EQ(frames.size(), 1U);
}

TEST_F(TransportTest, GuardStopsTheBridgeButNotUs) {
	const Peer one{"peer1"}, two{"peer2"};
	one.send(frame_to(kMulticast1905, kPeerA));
	run_a_moment();
	EXPECT_EQ(frames.size(), 1U);
	EXPECT_EQ(two.received().size(), 1U) << "the bridge passes it on without the rules";
	ASSERT_TRUE(install_bridge_guard());
	ASSERT_TRUE(install_bridge_guard()) << "twice is fine";
	one.send(frame_to(kMulticast1905, kPeerA));
	one.send(frame_to(kPeerB, kPeerA));
	run_a_moment();
	EXPECT_EQ(frames.size(), 2U);
	const auto passed = two.received();
	ASSERT_EQ(passed.size(), 1U) << "only the unicast frame";
	EXPECT_EQ(passed[0][5], kPeerB.octets[5]);
	EXPECT_TRUE(transport->send("lan2", kMulticast1905, kEtherType1905, Bytes(46, 1)));
	run_a_moment();
	EXPECT_EQ(two.received().size(), 1U) << "what we send is not affected";
	clean_up_bridge();
	one.send(frame_to(kMulticast1905, kPeerA));
	run_a_moment();
	EXPECT_EQ(two.received().size(), 1U);
}

TEST_F(TransportTest, FollowsTheBridgeMembers) {
	run_a_moment();
	(void)transport->take_new_cable();
	EXPECT_FALSE(transport->take_new_cable());
	ASSERT_TRUE(ip({"link", "set", "wan", "master", "br-lan"}));
	run_a_moment();
	EXPECT_EQ(port_names(), (std::vector<std::string>{"lan1", "lan2", "wan"}));
	EXPECT_TRUE(transport->take_new_cable());
	EXPECT_TRUE(leave_bridge("wan"));
	EXPECT_FALSE(in_bridge("br-lan", "wan"));
	EXPECT_FALSE(leave_bridge("missing"));
	ASSERT_TRUE(ip({"link", "set", "peer1", "down"}));
	run_a_moment();
	EXPECT_EQ(port_names(), std::vector<std::string>{"lan2"});
	EXPECT_FALSE(transport->take_new_cable());
	ASSERT_TRUE(ip({"link", "set", "peer1", "up"}));
	run_a_moment();
	EXPECT_TRUE(transport->take_new_cable());
}

TEST_F(TransportTest, InterfaceCreatedAgain) {
	ASSERT_TRUE(ip({"link", "del", "lan1"}));
	ASSERT_TRUE(make_cable("lan1", "peer1"));
	ASSERT_TRUE(ip({"link", "set", "lan1", "master", "br-lan"}));
	run_a_moment();
	Peer{"peer1"}.send(frame_to(kMulticast1905, kPeerA));
	run_a_moment();
	EXPECT_EQ(frames.size(), 1U);
}

#include <gtest/gtest.h>

#include <algorithm>
#include <deque>
#include <memory>
#include <random>

#include "mesh/al.hpp"
#include "samples.hpp"

using namespace samples;
using namespace std::chrono_literals;

namespace {

const Time kStart{std::chrono::hours{1}};

struct Sent {
	std::string port;
	MacAddr destination;
	std::uint16_t ether_type;
	Bytes payload;
};

class FakeTransport : public Transport {
public:
	std::vector<Port> list;
	std::vector<Sent> sent;
	std::function<void(const Sent&)> forward;

	[[nodiscard]] std::vector<Port> ports() const override { return list; }
	bool send(const std::string& port, const MacAddr& destination, std::uint16_t ether_type, ByteView payload) override {
		sent.push_back({port, destination, ether_type, Bytes(payload.begin(), payload.end())});
		if (forward) forward(Sent{sent.back()});
		return true;
	}
	std::vector<Sent> take(std::uint16_t ether_type = kEtherType1905) {
		std::vector<Sent> result;
		for (auto& item : std::exchange(sent, {}))
			if (item.ether_type == ether_type) result.push_back(std::move(item));
		return result;
	}
};

Port port(const std::string& name, std::uint8_t last) {
	Port p;
	p.name = name;
	p.mac = mac(last);
	return p;
}

constexpr MacAddr kUs = mac(1);
constexpr MacAddr kPeer = mac(100);      // AL MAC
constexpr MacAddr kPeerPort = mac(101);  // its interface
constexpr MacAddr kRelay = mac(110);
constexpr MacAddr kRelayPort = mac(111);

// One device with two ports, frames made by hand.
class SingleLayer : public ::testing::Test {
protected:
	SingleLayer() {
		transport.list = {port("lan1", 2), port("lan2", 3)};
		al.on_message([this](const Received& message, Time) { received.push_back(message); });
		al.on_failure([this](const MacAddr& peer, const Cmdu& cmdu, Time) { failed.emplace_back(peer, cmdu); });
	}
	void frame(const Cmdu& cmdu, bool relay = false, const MacAddr& destination = kMulticast1905, const std::string& in = "lan1",
	           const MacAddr& source = kPeerPort) {
		for (const auto& payload : encode(cmdu, relay)) al.receive({in, destination, source, kEtherType1905, payload}, now);
	}
	void discovery(const std::string& in = "lan1", const MacAddr& peer = kPeer, const MacAddr& source = kPeerPort) {
		Cmdu cmdu{MessageType::topology_discovery, ++peer_mid, {}};
		frame(cmdu.add(AlMac{peer}).add(InterfaceMac{source}), false, kMulticast1905, in, source);
	}
	static Cmdu search(std::uint16_t mid, const MacAddr& from = kPeer) {
		Cmdu cmdu{MessageType::autoconfig_search, mid, {}};
		cmdu.add(AlMac{from}).add(SearchedRole{}).add(SearchedBand{1});
		return cmdu;
	}

	FakeTransport transport;
	AbstractionLayer al{transport, kUs, 42};
	std::vector<Received> received;
	std::vector<std::pair<MacAddr, Cmdu>> failed;
	Time now{kStart};
	std::uint16_t peer_mid{500};
};

// Devices joined by cables. Delivery is by queue, or nested inside send().
class Network {
public:
	struct Node {
		MacAddr al_mac;
		FakeTransport transport;
		std::unique_ptr<AbstractionLayer> al;
		std::vector<Received> received;
	};

	explicit Network(std::size_t count, bool nested = false) : nested_{nested} {
		for (std::size_t i = 0; i < count; ++i) {
			auto node = std::make_unique<Node>();
			node->al_mac = mac(static_cast<std::uint8_t>(10 * (i + 1)));
			node->al = std::make_unique<AbstractionLayer>(node->transport, node->al_mac, static_cast<std::uint32_t>(i));
			node->al->on_message([raw = node.get()](const Received& message, Time) { raw->received.push_back(message); });
			node->transport.forward = [this, i](const Sent& sent) { transmit(i, sent); };
			nodes.push_back(std::move(node));
		}
	}
	void connect(std::size_t a, std::size_t b) {
		const auto end = [this](std::size_t node) {
			auto& list = nodes[node]->transport.list;
			const auto number = static_cast<std::uint8_t>(list.size() + 1);
			list.push_back(port("eth" + std::to_string(number), static_cast<std::uint8_t>(10 * (node + 1) + number)));
			return std::pair{node, list.back()};
		};
		const auto one = end(a);
		const auto two = end(b);
		links_.emplace_back(one, two);
	}
	void run() {
		while (!queue_.empty()) {
			ASSERT_LT(frames, 10000U) << "storm";
			const auto [node, frame] = queue_.front();
			queue_.pop_front();
			nodes[node]->al->receive(frame, now);
		}
	}
	void tick() {
		for (const auto& node : nodes) node->al->tick(now);
		run();
	}
	// Discovery, and then a clean slate for counting.
	void settle() {
		tick();
		for (const auto& node : nodes) {
			node->received.clear();
			node->transport.sent.clear();
		}
		frames = 0;
	}

	std::vector<std::unique_ptr<Node>> nodes;
	Time now{kStart};
	std::size_t frames{0};

private:
	void transmit(std::size_t from, const Sent& sent) {
		for (const auto& [one, two] : links_) {
			for (const auto& [here, there] : {std::pair{one, two}, std::pair{two, one}}) {
				if (here.first != from || (!sent.port.empty() && here.second.name != sent.port)) continue;
				++frames;
				Frame frame{there.second.name, sent.destination, here.second.mac, sent.ether_type, sent.payload};
				frame.payload.resize(std::max<std::size_t>(frame.payload.size(), 46));
				if (nested_) {
					nodes[there.first]->al->receive(frame, now);
				} else {
					queue_.emplace_back(there.first, std::move(frame));
				}
			}
		}
	}

	bool nested_;
	std::vector<std::pair<std::pair<std::size_t, Port>, std::pair<std::size_t, Port>>> links_;
	std::deque<std::pair<std::size_t, Frame>> queue_;
};

Cmdu notification(const MacAddr& from) {
	Cmdu cmdu{MessageType::topology_notification, 0, {}};
	cmdu.add(AlMac{from});
	return cmdu;
}

}  // namespace

TEST_F(SingleLayer, DiscoveryOnEveryPortAtOnceAndEveryMinute) {
	al.tick(now);
	const auto all = std::exchange(transport.sent, {});
	ASSERT_EQ(all.size(), 4U);
	for (std::size_t i = 0; i < 2; ++i) {
		const auto& hello = all[2 * i];
		EXPECT_EQ(hello.port, transport.list[i].name);
		EXPECT_EQ(hello.destination, kMulticast1905);
		EXPECT_EQ(hello.payload[7], 0x80);
		const auto cmdu = Reassembler{}.add(kUs, hello.payload, now);
		ASSERT_TRUE(cmdu);
		EXPECT_EQ(cmdu->type, MessageType::topology_discovery);
		EXPECT_EQ(cmdu->find<AlMac>()->mac, kUs);
		EXPECT_EQ(cmdu->find<InterfaceMac>()->mac, transport.list[i].mac);
		EXPECT_EQ(all[2 * i + 1].destination, kMulticastLldp);
		EXPECT_EQ(all[2 * i + 1].payload, encode_lldp(kUs, transport.list[i].mac));
	}
	al.tick(now += 59s);
	EXPECT_TRUE(transport.sent.empty());
	al.tick(now += 1s);
	EXPECT_EQ(transport.sent.size(), 4U);
}

TEST_F(SingleLayer, PortsComeAndGo) {
	al.tick(now);
	transport.sent.clear();
	discovery("lan2");
	EXPECT_EQ(al.neighbors().size(), 1U);

	transport.list.push_back(port("rax0", 4));
	al.tick(now += 200ms);
	auto sent = transport.take();
	ASSERT_EQ(sent.size(), 1U);
	EXPECT_EQ(sent[0].port, "rax0");

	const auto lan2 = transport.list[1];
	transport.list.erase(transport.list.begin() + 1);
	al.tick(now += 200ms);
	EXPECT_TRUE(al.neighbors().empty());
	EXPECT_TRUE(transport.take().empty());
	// The way to the device is gone, so the bridge has to find it.
	al.send(kPeer, {MessageType::topology_query, 0, {}}, now);
	sent = transport.take();
	ASSERT_EQ(sent.size(), 1U);
	EXPECT_EQ(sent[0].port, "");
	EXPECT_EQ(sent[0].destination, kPeerPort);

	transport.list.push_back(lan2);
	al.tick(now += 200ms);
	EXPECT_EQ(transport.take().size(), 1U);
}

TEST_F(SingleLayer, NeighborsExpireAndShowBridges) {
	al.tick(now);
	discovery();
	ASSERT_EQ(al.neighbors().size(), 1U);
	EXPECT_EQ(al.neighbors()[0].al_mac, kPeer);
	EXPECT_EQ(al.neighbors()[0].interface_mac, kPeerPort);
	EXPECT_EQ(al.neighbors()[0].port, "lan1");
	EXPECT_TRUE(al.neighbors()[0].bridged);
	al.receive({"lan1", kMulticastLldp, kPeerPort, kEtherTypeLldp, encode_lldp(kPeer, kPeerPort)}, now);
	EXPECT_FALSE(al.neighbors()[0].bridged);
	EXPECT_TRUE(received.empty());

	al.tick(now + 69s);
	EXPECT_EQ(al.neighbors().size(), 1U);
	al.tick(now + 70s);
	EXPECT_TRUE(al.neighbors().empty());
}

TEST_F(SingleLayer, RelaysTheSameOctetsOnceToAllOtherPorts) {
	transport.list.push_back(port("rax0", 4));
	const auto cmdu = search(7);
	frame(cmdu, true);
	auto sent = transport.take();
	ASSERT_EQ(sent.size(), 2U);
	EXPECT_EQ(sent[0].port, "lan2");
	EXPECT_EQ(sent[1].port, "rax0");
	for (const auto& item : sent) {
		EXPECT_EQ(item.payload, encode(cmdu, true)[0]);
		EXPECT_EQ(item.destination, kMulticast1905);
	}
	ASSERT_EQ(received.size(), 1U);
	EXPECT_TRUE(received[0].relayed);

	// Again over the backhaul, from another relay, and as the unicast copy.
	frame(cmdu, true);
	frame(cmdu, true, kMulticast1905, "lan2", kRelayPort);
	frame(cmdu, false, kUs);
	EXPECT_TRUE(transport.take().empty());
	EXPECT_EQ(received.size(), 1U);

	now += 1s;
	frame(cmdu, true);
	EXPECT_EQ(transport.take().size(), 2U);
	EXPECT_EQ(received.size(), 2U);
}

TEST_F(SingleLayer, RelaysFragmentsUnchanged) {
	auto cmdu = search(7);
	cmdu.tlvs.push_back({0x0B, Bytes(1400, 1)});
	cmdu.tlvs.push_back({0x0B, Bytes(1400, 2)});
	const auto payloads = encode(cmdu, true);
	ASSERT_EQ(payloads.size(), 2U);
	al.receive({"lan1", kMulticast1905, kPeerPort, kEtherType1905, payloads[1]}, now);
	EXPECT_TRUE(transport.sent.empty());
	al.receive({"lan1", kMulticast1905, kPeerPort, kEtherType1905, payloads[0]}, now);
	const auto sent = transport.take();
	ASSERT_EQ(sent.size(), 2U);
	EXPECT_EQ(sent[0].payload, payloads[0]);
	EXPECT_EQ(sent[1].payload, payloads[1]);
	EXPECT_EQ(received.size(), 1U);
}

TEST_F(SingleLayer, DoesNotRelayWhatIsNotToBeRelayed) {
	frame(search(1), false);                                                  // no relay bit
	frame(Cmdu{MessageType::topology_query, 2, {}}.add(AlMac{kPeer}), true);  // not a relayed type
	frame(search(3), true, kUs);                                              // unicast
	frame(Cmdu{MessageType::autoconfig_search, 4, {}}, true);                 // sender unknown
	EXPECT_EQ(received.size(), 4U);
	frame(Cmdu{MessageType::topology_discovery, 5, {}}.add(AlMac{kPeer}), true);
	EXPECT_EQ(received.size(), 4U);
	EXPECT_TRUE(transport.take().empty());
}

TEST_F(SingleLayer, DropsOwnMessagesAndThoseForOthers) {
	frame(search(1, kUs), true);
	frame(search(2), true, kMulticast1905, "lan1", mac(3));  // from our lan2
	frame(search(3), true, kMulticast1905, "lan1", kUs);
	frame(search(4), true, mac(77));
	frame(search(5), true, kMulticastLldp);
	frame(search(6), true, kMulticast1905, "lan1", kMulticast1905);
	frame(search(7, MacAddr{}), true);
	discovery("lan1", kUs);
	EXPECT_TRUE(received.empty());
	EXPECT_TRUE(al.neighbors().empty());
	EXPECT_TRUE(transport.sent.empty());

	frame(search(8), false, kUs);
	frame(search(9), false, mac(3));  // address of another port of ours
	EXPECT_EQ(received.size(), 2U);
}

TEST_F(SingleLayer, UnicastGoesToTheAddressTheDeviceSendsFrom) {
	const Cmdu query{MessageType::topology_query, 0, {}};
	const auto target = [&] {
		al.send(kPeer, query, now);
		const auto sent = transport.take();
		EXPECT_EQ(sent.size(), 1U);
		return std::pair{sent.at(0).port, sent.at(0).destination};
	};
	EXPECT_EQ(target(), (std::pair{std::string{}, kPeer}));  // never heard of

	// Through a relay: the source is the relay's and must not be used.
	discovery("lan2", kRelay, kRelayPort);
	frame(search(1), true, kMulticast1905, "lan2", kRelayPort);
	EXPECT_EQ(received.back().al_mac, kPeer);
	transport.take();
	EXPECT_EQ(target(), (std::pair{std::string{"lan2"}, kPeer}));
	al.learn(kPeer, kRelayPort, "lan2", now);
	EXPECT_EQ(target(), (std::pair{std::string{"lan2"}, kPeer}));

	// Its M1 has no AL MAC TLV, but it was bridged with the real source.
	frame({MessageType::autoconfig_wsc, 2, {}}, false, kUs, "lan2");
	EXPECT_EQ(received.back().al_mac, kPeerPort);
	al.learn(kPeer, kPeerPort, "lan2", now);
	EXPECT_EQ(target(), (std::pair{std::string{"lan2"}, kPeerPort}));
	frame({MessageType::autoconfig_wsc, 3, {}}, false, kUs, "lan2");
	EXPECT_EQ(received.back().al_mac, kPeer);

	// A later relayed message does not spoil it, direct contact wins.
	frame(search(4), true, kMulticast1905, "lan2", kRelayPort);
	transport.take();
	EXPECT_EQ(target(), (std::pair{std::string{"lan2"}, kPeerPort}));
	discovery("lan1", kPeer, mac(102));
	frame(search(5), true, kMulticast1905, "lan2", kRelayPort);
	transport.take();
	EXPECT_EQ(target(), (std::pair{std::string{"lan1"}, mac(102)}));
}

TEST_F(SingleLayer, LearnInsideTheHandlerKnowsTheRelay) {
	// Nothing is known yet about the relay itself.
	al.on_message([this](const Received& message, Time at) { al.learn(message.al_mac, message.source, message.port, at); });
	frame(search(1), true, kMulticast1905, "lan2", kRelayPort);
	transport.take();
	al.send(kPeer, {MessageType::topology_query, 0, {}}, now);
	EXPECT_EQ(transport.take().at(0).destination, kPeer);
}

TEST_F(SingleLayer, TopologyResponseTellsTheSender) {
	Cmdu response{MessageType::topology_response, 9, {}};
	frame(response.add(DeviceInformation{kPeer, {}}), false, kUs, "lan2", mac(103));
	ASSERT_EQ(received.size(), 1U);
	EXPECT_EQ(received[0].al_mac, kPeer);
}

TEST_F(SingleLayer, RepeatsThreeTimesAndGivesUp) {
	discovery();
	const auto mid = al.send(kPeer, {MessageType::policy_config_request, 0, {}}, now, true);
	const auto first = transport.take();
	ASSERT_EQ(first.size(), 1U);
	al.tick(now);
	transport.sent.clear();
	al.tick(now += 999ms);
	EXPECT_TRUE(transport.take().empty());
	al.tick(now += 1ms);
	for (int i = 0; i < 3; ++i) {
		const auto again = transport.take();
		ASSERT_EQ(again.size(), 1U) << i;
		EXPECT_EQ(again[0].payload, first[0].payload);
		EXPECT_TRUE(failed.empty());
		al.tick(now += 1s);
	}
	EXPECT_TRUE(transport.take().empty());
	ASSERT_EQ(failed.size(), 1U);
	EXPECT_EQ(failed[0].first, kPeer);
	EXPECT_EQ(failed[0].second.mid, mid);
	al.tick(now += 5s);
	EXPECT_EQ(failed.size(), 1U);
}

TEST_F(SingleLayer, AckNeedsTheRightMidAndSender) {
	discovery();
	discovery("lan2", kRelay, kRelayPort);
	const auto mid = al.send(kPeer, {MessageType::client_steering_request, 0, {}}, now, true);
	const Cmdu good{MessageType::ack, mid, {}};
	frame(good, false, kUs, "lan2", kRelayPort);
	frame({MessageType::ack, static_cast<std::uint16_t>(mid + 1), {}}, false, kUs);
	EXPECT_TRUE(received.empty());
	al.tick(now += 1s);
	transport.sent.clear();

	frame(Cmdu{good}.add(ErrorCode{2, mac(20)}), false, kUs);
	ASSERT_EQ(received.size(), 1U);
	EXPECT_EQ(received[0].cmdu.find<ErrorCode>()->reason, 2);
	for (int i = 0; i < 5; ++i) al.tick(now += 1s);
	EXPECT_TRUE(transport.take().empty());
	EXPECT_TRUE(failed.empty());
}

TEST_F(SingleLayer, AckGoesBackWithTheSameMid) {
	frame({MessageType::client_steering_request, 0, {}}, false, kUs);
	ASSERT_EQ(received.size(), 1U);
	al.ack(received[0], {{2, mac(20)}, {2, mac(21)}}, now);
	const auto sent = transport.take();
	ASSERT_EQ(sent.size(), 1U);
	EXPECT_EQ(sent[0].destination, kPeerPort);
	const auto cmdu = Reassembler{}.add(kUs, sent[0].payload, now);
	EXPECT_EQ(cmdu->mid, 0);  // also after the peer's counter wrapped
	EXPECT_EQ(cmdu->all<ErrorCode>().size(), 2U);
}

TEST_F(SingleLayer, MidWrapsWithoutZeroAndKeepsAGivenOne) {
	const Cmdu query{MessageType::topology_query, 0, {}};
	auto previous = al.send(kPeer, query, now);
	bool wrapped{false};
	for (int i = 0; i < 70000; ++i) {
		const auto mid = al.send(kPeer, query, now);
		ASSERT_NE(mid, 0);
		ASSERT_EQ(mid, previous == 0xFFFF ? 1 : previous + 1);
		wrapped = wrapped || mid < previous;
		previous = mid;
		transport.sent.clear();
	}
	EXPECT_TRUE(wrapped);
	EXPECT_EQ(al.send(kPeer, {MessageType::topology_response, 0xBEEF, {}}, now), 0xBEEF);
}

TEST_F(SingleLayer, TablesAreBounded) {
	al.tick(now);
	const auto address = [](unsigned i) { return MacAddr{{0x06, 0, 0, 0, static_cast<std::uint8_t>(i >> 8U), static_cast<std::uint8_t>(i)}}; };
	discovery();
	al.protect(kPeer, true);
	for (unsigned i = 0; i < 1000; ++i) {
		now += 1ms;
		discovery("lan1", address(i), address(i));
		frame(search(static_cast<std::uint16_t>(i), address(5000 + i)), true);
		al.receive({"lan1", kMulticastLldp, kPeerPort, kEtherTypeLldp, encode_lldp(address(i), kPeerPort)}, now);
	}
	EXPECT_EQ(al.neighbors().size(), 64U);
	transport.sent.clear();
	al.send_reliable_multicast(notification(kUs), now);
	EXPECT_EQ(transport.take().size(), 2 + 64U);
	// Ours is still there, although it is the oldest.
	al.send(kPeer, {MessageType::topology_query, 0, {}}, now);
	EXPECT_EQ(transport.take().at(0).destination, kPeerPort);

	// The newest 1024 messages are remembered.
	received.clear();
	for (unsigned i = 0; i < 3000; ++i) frame({MessageType::topology_query, static_cast<std::uint16_t>(i), {}}, false, kUs);
	EXPECT_EQ(received.size(), 3000U);
	frame({MessageType::topology_query, 2999, {}}, false, kUs);
	EXPECT_EQ(received.size(), 3000U);
}

TEST_F(SingleLayer, NewDeviceGetsIntoAFullTable) {
	al.tick(now);
	discovery();
	al.protect(kPeer, true);
	for (std::uint8_t i = 0; i < 100; ++i) {
		now += 1ms;
		const MacAddr made_up{{0x06, 0, 0, 0, 0, i}};
		discovery("lan1", made_up, made_up);
	}
	const auto known = [this](const MacAddr& device) {
		const auto list = al.neighbors();
		return std::ranges::any_of(list, [&](const Neighbor& item) { return item.al_mac == device; });
	};
	now += 1ms;
	discovery("lan2", kRelay, kRelayPort);
	EXPECT_TRUE(known(kRelay));
	EXPECT_TRUE(known(kPeer));
	EXPECT_EQ(al.neighbors().size(), 64U);
	transport.sent.clear();
	al.send(kRelay, {MessageType::topology_query, 0, {}}, now);
	EXPECT_EQ(transport.take().at(0).destination, kRelayPort);
	// No longer ours: treated like the others.
	al.protect(kPeer, false);
	for (std::uint8_t i = 100; i < 200; ++i) {
		now += 1ms;
		const MacAddr made_up{{0x06, 0, 0, 0, 0, i}};
		discovery("lan1", made_up, made_up);
	}
	EXPECT_FALSE(known(kPeer));
}

TEST_F(SingleLayer, RandomFramesNeverCrash) {
	std::mt19937 random{4};
	std::vector<Bytes> good;
	each([&](const char*, const auto& content) {
		static constexpr std::array types{MessageType::topology_discovery, MessageType::topology_notification, MessageType::topology_response,
		                                  MessageType::autoconfig_search, MessageType::ack};
		for (const auto type : types) good.push_back(encode(Cmdu{type, 1, {}}.add(AlMac{kPeer}).add(content), true)[0]);
	});
	for (int i = 0; i < 100000; ++i) {
		auto payload = good[random() % good.size()];
		payload[random() % payload.size()] = static_cast<std::uint8_t>(random());
		if (random() % 8 == 0) payload.resize(random() % payload.size());
		al.receive({random() % 2 == 0 ? "lan1" : "gone", kMulticast1905, mac(static_cast<std::uint8_t>(random())), kEtherType1905, payload}, now += 1ms);
		if (i % 200 == 0) al.tick(now);
		transport.sent.clear();
		received.clear();
	}
	EXPECT_LE(al.neighbors().size(), 64U);
}

TEST(Network, LineRelaysToTheFarEndAndBack) {
	Network net{3};
	net.connect(0, 1);
	net.connect(1, 2);
	net.settle();
	EXPECT_EQ(net.nodes[0]->al->neighbors().size(), 1U);
	EXPECT_EQ(net.nodes[1]->al->neighbors().size(), 2U);

	const auto mid = net.nodes[0]->al->send_relayed_multicast(notification(net.nodes[0]->al_mac), net.now);
	net.run();
	EXPECT_EQ(net.frames, 2U);
	for (const std::size_t i : {std::size_t{1}, std::size_t{2}}) {
		ASSERT_EQ(net.nodes[i]->received.size(), 1U);
		EXPECT_EQ(net.nodes[i]->received[0].al_mac, net.nodes[0]->al_mac);
		EXPECT_EQ(net.nodes[i]->received[0].cmdu.mid, mid);
	}
	EXPECT_TRUE(net.nodes[0]->received.empty());
	// The far end answers to the AL MAC, which the middle one leaves to its bridge.
	net.nodes[2]->al->send(net.nodes[0]->al_mac, {MessageType::autoconfig_response, mid, {}}, net.now);
	EXPECT_EQ(net.nodes[2]->transport.sent.back().destination, net.nodes[0]->al_mac);
	net.run();
	EXPECT_TRUE(std::ranges::none_of(net.nodes[1]->received, [](const Received& r) { return r.cmdu.type == MessageType::autoconfig_response; }));
}

TEST(Network, TriangleHasNoStorm) {
	for (const bool nested : {false, true}) {
		Network net{3, nested};
		net.connect(0, 1);
		net.connect(1, 2);
		net.connect(2, 0);
		net.settle();
		for (const auto& node : net.nodes) EXPECT_EQ(node->al->neighbors().size(), 2U);

		net.nodes[0]->al->send_relayed_multicast(notification(net.nodes[0]->al_mac), net.now);
		net.run();
		// Two from the sender and one from each of the others.
		EXPECT_EQ(net.frames, 4U);
		EXPECT_TRUE(net.nodes[0]->received.empty());
		EXPECT_EQ(net.nodes[1]->received.size(), 1U);
		EXPECT_EQ(net.nodes[2]->received.size(), 1U);

		// Fragmented as well.
		net.frames = 0;
		auto big = notification(net.nodes[0]->al_mac);
		big.tlvs.push_back({0x0B, Bytes(4000, 1)});
		net.nodes[0]->al->send_relayed_multicast(big, net.now);
		net.run();
		EXPECT_EQ(net.frames, 4 * encode(big, true).size());
		EXPECT_EQ(net.nodes[1]->received.size(), 2U);
		EXPECT_EQ(net.nodes[2]->received.size(), 2U);
	}
}

TEST(Network, ReliableMulticastArrivesOnce) {
	Network net{3};
	net.connect(0, 1);
	net.connect(1, 2);
	net.connect(2, 0);
	net.settle();
	net.nodes[0]->al->send_reliable_multicast(notification(net.nodes[0]->al_mac), net.now);
	net.run();
	EXPECT_EQ(net.frames, 6U);
	const auto& sent = net.nodes[0]->transport.sent;
	ASSERT_EQ(sent.size(), 4U);
	EXPECT_EQ(sent[0].payload[7], 0xC0);
	EXPECT_EQ(sent[2].payload[7], 0x80);
	EXPECT_TRUE(std::equal(sent[0].payload.begin() + 4, sent[0].payload.begin() + 6, sent[2].payload.begin() + 4));
	EXPECT_EQ(net.nodes[1]->received.size(), 1U);
	EXPECT_EQ(net.nodes[2]->received.size(), 1U);
}

TEST(Network, AckAndAnswerFromInsideTheHandler) {
	for (const bool nested : {false, true}) {
		Network net{2, nested};
		net.connect(0, 1);
		net.settle();
		auto& agent = *net.nodes[1];
		agent.al->on_message([&agent](const Received& message, Time now) {
			agent.received.push_back(message);
			if (message.cmdu.type != MessageType::beacon_metrics_query) return;
			agent.al->ack(message, {}, now);
			agent.al->send(message.al_mac, {MessageType::beacon_metrics_response, 0, {}}, now, true);
		});
		auto& controller = *net.nodes[0];
		controller.al->on_message([&controller](const Received& message, Time now) {
			controller.received.push_back(message);
			if (message.cmdu.type == MessageType::beacon_metrics_response) controller.al->ack(message, {}, now);
		});
		bool failed{false};
		for (const auto& node : net.nodes) node->al->on_failure([&failed](const MacAddr&, const Cmdu&, Time) { failed = true; });

		controller.al->send(agent.al_mac, {MessageType::beacon_metrics_query, 0, {}}, net.now, true);
		net.run();
		ASSERT_EQ(controller.received.size(), 2U);
		EXPECT_EQ(controller.received[0].cmdu.type, MessageType::ack);
		EXPECT_EQ(controller.received[0].al_mac, agent.al_mac);
		EXPECT_EQ(agent.received.size(), 2U);
		EXPECT_EQ(net.frames, 4U);
		for (int i = 0; i < 10; ++i) {
			net.now += 1s;
			net.tick();
		}
		EXPECT_EQ(net.frames, 4U);  // nothing repeated
		EXPECT_FALSE(failed);
	}
}

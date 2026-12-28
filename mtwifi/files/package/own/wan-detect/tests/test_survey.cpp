#include <gtest/gtest.h>

#include "packets.hpp"
#include "survey.hpp"

namespace wandetect {
namespace {

using namespace test;

constexpr Mac kEth1Mac{0xC8, 0x9C, 0xBB, 0xB2, 0x3C, 0xE0};
constexpr Ipv4 kLanAddress{ip(192, 168, 1, 1)};
constexpr std::size_t kLan1{0}, kLan2{1}, kLan3{2}, kEth1{3};

Question question(std::size_t port) { return {port == kEth1 ? kEth1Mac : kOurs, 1000 + static_cast<std::uint32_t>(port)}; }

Survey survey(bool router = true) {
	OwnAddresses own{{kOurs, kEth1Mac}, {kLanAddress}, {}};
	if (router) own.lan.push_back({kLanAddress, ip(255, 255, 255, 0)});
	Survey result{std::move(own)};
	for (std::size_t port{0}; port < kJacks.size(); ++port) result.add_port(std::string{kJacks[port]}, true, question(port));
	return result;
}

OfferText answer_to(std::size_t port) {
	OfferText text;
	text.to = question(port);
	return text;
}

TEST(Survey, FindsOneProvider) {
	auto test = survey();
	test.receive(kLan2, offer(answer_to(kLan2)));
	const auto choice = choose(test.results(), "eth1");
	EXPECT_EQ(choice.port, "lan2");
	EXPECT_EQ(choice.service, Service::Dhcp);
	EXPECT_TRUE(choice.certain);
}

TEST(Survey, NothingAnswers) {
	const auto test = survey();
	const auto choice = choose(test.results(), "eth1");
	EXPECT_FALSE(choice.port);
	EXPECT_FALSE(choice.certain);
	EXPECT_TRUE(probe_json(test.results(), choice).ends_with("],\"wan\":null,\"type\":null,\"certain\":false}"));
}

TEST(Survey, AnAnswerBelongsToTheJackItCameInAt) {
	auto test = survey();
	test.receive(kLan3, offer(answer_to(kLan1)));  // the switch had flooded the question
	EXPECT_FALSE(test.results()[kLan1].dhcp);
	EXPECT_TRUE(test.results()[kLan3].dhcp);
}

TEST(Survey, AnswersToOthersDoNotCount) {
	auto test = survey();
	auto text = answer_to(kLan1);
	text.to.id = 99;
	test.receive(kLan1, offer(text));
	text = answer_to(kLan1);
	text.to.mac = kServer;
	test.receive(kLan1, offer(text));
	test.receive(kLan1, pado("AC", {kOurs, 99}));
	test.receive(kLan1, pado("AC", {kServer, question(kLan1).id}));
	EXPECT_FALSE(test.results()[kLan1].answers());
}

// A satellite that bridges back to our own LAN shows us our own dnsmasq.
TEST(Survey, OurOwnServerDoesNotCount) {
	auto test = survey();
	auto text = answer_to(kLan1);
	text.server = kLanAddress;
	text.from = kServer;  // a repeater has put its own MAC address there
	test.receive(kLan1, offer(text));
	EXPECT_FALSE(test.results()[kLan1].dhcp);

	text = answer_to(kLan1);
	text.from = kEth1Mac;
	test.receive(kLan1, offer(text));
	EXPECT_FALSE(test.results()[kLan1].dhcp);

	test.receive(kLan1, pado("AC", question(kLan1), kEth1Mac));
	EXPECT_FALSE(test.results()[kLan1].pppoe);
}

TEST(Survey, ALoopCableIsNoticedAtBothEnds) {
	auto test = survey();
	test.receive(kLan2, build_discover(question(kLan1)));
	test.receive(kLan2, offer(answer_to(kLan2)));
	EXPECT_TRUE(test.results()[kLan1].looped);
	EXPECT_TRUE(test.results()[kLan2].looped);
	EXPECT_FALSE(test.results()[kLan3].looped);
	EXPECT_FALSE(choose(test.results(), "eth1").certain);

	auto other = survey();
	other.receive(kLan1, build_padi(question(kLan3)));
	EXPECT_TRUE(other.results()[kLan1].looped);
	EXPECT_TRUE(other.results()[kLan3].looped);
}

TEST(Survey, QuestionsOfOthersAreNoLoop) {
	auto test = survey();
	test.receive(kLan2, build_discover({kServer, question(kLan1).id}));
	test.receive(kLan2, build_discover({kOurs, 5}));
	EXPECT_FALSE(test.results()[kLan2].looped);
}

TEST(Survey, AServerForOurOwnLanIsMarked) {
	auto text = answer_to(kLan1);
	text.server = text.gateway = ip(192, 168, 1, 254);
	text.address = ip(192, 168, 1, 77);
	auto test = survey();
	test.receive(kLan1, offer(text));
	EXPECT_TRUE(test.results()[kLan1].on_lan);
	EXPECT_FALSE(choose(test.results(), "eth1").certain);

	// In access point mode that is the main router, just what is looked for.
	auto access_point = survey(false);
	access_point.receive(kLan1, offer(text));
	EXPECT_TRUE(choose(access_point.results(), "").certain);
}

TEST(Survey, TheOfferWithAGatewayWins) {
	auto test = survey();
	auto without = answer_to(kLan1);
	without.gateway = 0;
	without.server = ip(10, 0, 0, 1);
	test.receive(kLan1, offer(without));
	test.receive(kLan1, offer(answer_to(kLan1)));
	test.receive(kLan1, offer(without));
	EXPECT_EQ(test.results()[kLan1].server, ip(100, 64, 0, 1));
}

PortResult dhcp(std::string name, Ipv4 gateway = ip(10, 0, 0, 1)) {
	PortResult result;
	result.name = std::move(name);
	result.carrier = result.dhcp = true;
	result.gateway = gateway;
	return result;
}

TEST(Choose, PppoeBeatsDhcp) {
	std::vector<PortResult> results{dhcp("lan1"), dhcp("lan3")};
	results[1].gateway = 0;
	results[1].pppoe = true;
	auto choice = choose(results, "lan1");
	EXPECT_EQ(choice.port, "lan3");
	EXPECT_EQ(choice.service, Service::Pppoe);
	EXPECT_FALSE(choice.certain);

	results.erase(results.begin());  // both services from one modem
	choice = choose(results, "lan1");
	EXPECT_EQ(choice.service, Service::Pppoe);
	EXPECT_TRUE(choice.certain);
}

TEST(Choose, SeveralAnswersAreNeverCertain) {
	EXPECT_EQ(choose(std::vector{dhcp("lan1", 0), dhcp("lan2")}, "lan1").port, "lan2");
	EXPECT_EQ(choose(std::vector{dhcp("lan1"), dhcp("lan2"), dhcp("eth1")}, "lan2").port, "lan2");
	EXPECT_EQ(choose(std::vector{dhcp("lan1"), dhcp("lan2"), dhcp("eth1")}, "").port, "eth1");
	EXPECT_FALSE(choose(std::vector{dhcp("lan1"), dhcp("lan2"), dhcp("eth1")}, "lan2").certain);
}

TEST(Choose, AnOfferWithoutGatewayIsNotCertain) {
	const auto choice = choose(std::vector{dhcp("lan1", 0)}, "eth1");
	EXPECT_EQ(choice.port, "lan1");
	EXPECT_FALSE(choice.certain);
}

TEST(ProbeJson, HasTheAgreedShape) {
	auto test = survey(false);
	OfferText text;
	text.to = question(kLan2);
	text.server = text.gateway = ip(192, 168, 80, 1);
	text.address = ip(192, 168, 80, 90);
	test.receive(kLan2, offer(text));
	const std::vector<PortResult> one{test.results()[kLan2]};
	EXPECT_EQ(probe_json(one, choose(one, "")),
	          R"({"ports":[{"name":"lan2","carrier":true,"dhcp":true,"server":"192.168.80.1","offer":"192.168.80.90","mask":"255.255.255.0",)"
	          R"("gateway":"192.168.80.1","pppoe":false,"ac":""}],"wan":"lan2","type":"dhcp","certain":true})");
}

}  // namespace
}  // namespace wandetect

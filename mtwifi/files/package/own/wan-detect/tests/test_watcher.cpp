#include <gtest/gtest.h>

#include <algorithm>
#include <functional>

#include "watcher.hpp"

namespace wandetect {
namespace {

using namespace std::chrono_literals;

constexpr Ipv4 kGateway{0x0A000001};

// A house with cables. Time only passes in run().
class House final : public Outside {
public:
	House() {
		for (const auto name : kJacks) now_.jacks.push_back({std::string{name}, false, 0, false});
		now_.enabled = now_.known = true;
		now_.wan = "eth1";
		now_.proto = "dhcp";
	}

	Situation look() override { return now_; }

	std::vector<PortResult> probe() override {
		tests.push_back(clock);
		std::vector<PortResult> results;
		for (const auto& jack : now_.jacks) {
			PortResult result;
			if (answers.contains(jack.name) && jack.carrier && !jack.settling) result = answers.at(jack.name);
			result.name = jack.name;
			result.carrier = jack.carrier;
			results.push_back(result);
		}
		if (during_probe) during_probe();
		return results;
	}

	bool assign(const std::string& name) override {
		moves.emplace_back(clock, name);
		if (!assign_works) return false;
		now_.wan = name;
		if (answers.contains(name)) now_.up = comes_up;
		return true;
	}

	void remember(const Memory& memory, bool lasting) override {
		noted = memory;
		if (lasting) saved.push_back(memory.worked);
	}

	Jack& jack(std::string_view name) {
		return *std::find_if(now_.jacks.begin(), now_.jacks.end(), [&](const Jack& one) { return one.name == name; });
	}
	void plug(std::string_view name) {
		jack(name).carrier = true;
		++jack(name).changes;
	}
	void unplug(std::string_view name) {
		jack(name).carrier = false;
		++jack(name).changes;
		if (now_.wan == name) now_.up = false;
	}
	void boot(Memory memory = {}) { watcher.emplace(*this, std::move(memory), clock); }

	// Lets time pass; the start of it is an event.
	void run(Seconds time) {
		const Seconds end{clock + time};
		int steps{0};
		for (;;) {
			const auto wait = watcher->step(clock);
			ASSERT_LT(++steps, 2000) << "busy";
			if (!wait || clock + *wait > end) break;
			ASSERT_GT(wait->count(), 0);
			clock += *wait;
		}
		clock = end;
	}

	Situation now_;
	std::map<std::string, PortResult, std::less<>> answers;
	std::function<void()> during_probe;
	bool assign_works{true};
	bool comes_up{true};
	Seconds clock{1000};
	std::vector<Seconds> tests;
	std::vector<std::pair<Seconds, std::string>> moves;
	std::vector<std::string> saved;
	Memory noted;
	std::optional<Watcher> watcher;
};

PortResult dhcp() {
	PortResult result;
	result.dhcp = true;
	result.gateway = kGateway;
	return result;
}

PortResult pppoe() {
	PortResult result;
	result.pppoe = true;
	return result;
}

class WatcherTest : public testing::Test {
protected:
	// Internet at eth1, a second router with a DHCP server at lan3.
	void start_working() {
		house.plug("eth1");
		house.plug("lan3");
		house.answers = {{"eth1", dhcp()}, {"lan3", dhcp()}};
		house.now_.up = true;
		house.boot();
		house.run(300s);
	}
	[[nodiscard]] const Status& status() const { return house.watcher->status(); }

	House house;
};

TEST_F(WatcherTest, FindsTheInternetAtAnotherJack) {
	house.plug("lan2");
	house.answers = {{"lan2", dhcp()}};
	house.boot();
	house.run(29s);
	EXPECT_TRUE(house.tests.empty());  // DHCP gets time after a boot
	EXPECT_EQ(status().state, State::Searching);
	house.run(61s);
	ASSERT_EQ(house.moves.size(), 1U);
	EXPECT_EQ(house.moves[0].second, "lan2");
	EXPECT_EQ(status().state, State::Ok);
	EXPECT_EQ(status().wan, "lan2");
	EXPECT_EQ(status().service, Service::Dhcp);
	EXPECT_EQ(status().last_change, house.moves[0].first);
}

TEST_F(WatcherTest, FollowsOneUplinkThroughAllFourJacks) {
	house.plug("eth1");
	house.answers["eth1"] = dhcp();
	house.now_.up = true;
	house.boot();
	house.run(90s);
	for (const std::string next : {"lan2", "lan1", "lan3", "eth1"}) {
		SCOPED_TRACE(next);
		house.unplug(house.now_.wan);
		house.plug(next);
		house.answers = {{next, dhcp()}};
		house.run(120s);
		ASSERT_EQ(house.now_.wan, next);
		EXPECT_EQ(status().state, State::Ok);
	}
	EXPECT_EQ(house.moves.size(), 4U);
}

TEST_F(WatcherTest, AWorkingWanIsLeftAlone) {
	start_working();
	house.plug("lan1");
	house.answers["lan1"] = pppoe();
	house.run(3600s);
	EXPECT_TRUE(house.tests.empty());
	EXPECT_TRUE(house.moves.empty());
	EXPECT_EQ(status().state, State::Ok);
	EXPECT_EQ(house.saved, std::vector<std::string>{"eth1"});   // one write to the flash
	EXPECT_EQ(house.watcher->step(house.clock), std::nullopt);  // and nothing to do until something happens
}

TEST_F(WatcherTest, DoesNothingWhenSwitchedOff) {
	house.plug("lan2");
	house.answers = {{"lan2", dhcp()}};
	house.now_.enabled = false;
	house.boot();
	EXPECT_EQ(house.watcher->step(house.clock), std::nullopt);
	EXPECT_EQ(status().state, State::Idle);
	EXPECT_TRUE(house.tests.empty());
}

TEST_F(WatcherTest, FollowsTheCable) {
	start_working();
	house.unplug("eth1");
	house.answers.erase("eth1");
	house.run(5s);
	house.plug("lan2");
	house.answers["lan2"] = dhcp();
	house.run(30s);
	ASSERT_EQ(house.moves.size(), 1U);
	EXPECT_EQ(house.moves[0].second, "lan2");
}

// The rule of the known LAN jacks.
TEST_F(WatcherTest, ASecondRouterOnTheLanDoesNotBecomeTheInternet) {
	start_working();
	house.unplug("eth1");
	house.run(7200s);
	EXPECT_FALSE(house.tests.empty());
	EXPECT_TRUE(house.moves.empty());
	EXPECT_EQ(status().reason, "lan_port");
}

// ... which the program knows after a restart as well.
TEST_F(WatcherTest, ARestartForgetsNoLanJack) {
	start_working();
	house.unplug("eth1");
	house.boot(house.noted);
	house.run(7200s);
	EXPECT_TRUE(house.moves.empty());
}

// ISP down, the modem still linked, and a new router is plugged in.
TEST_F(WatcherTest, AWanThatWorkedKeepsItsRoleWhileItsCableIsIn) {
	start_working();
	house.now_.up = false;
	house.answers.erase("eth1");
	for (const auto& found : {dhcp(), pppoe()}) {
		house.plug("lan1");
		house.answers["lan1"] = found;
		house.run(7200s);
		EXPECT_TRUE(house.moves.empty());
		EXPECT_EQ(status().reason, "wan_linked");
		house.unplug("lan1");
	}
}

// Everything starts after a power cut, the modem last.
TEST_F(WatcherTest, AfterAPowerCutTheModemGetsItsTime) {
	house.plug("lan3");
	house.answers = {{"lan3", dhcp()}};
	house.boot(Memory{"eth1", {}});
	house.run(100s);
	EXPECT_TRUE(house.moves.empty());
	house.plug("eth1");  // still starting
	house.run(3600s);
	EXPECT_TRUE(house.moves.empty());
	house.now_.up = true;
	house.run(10s);
	EXPECT_EQ(status().state, State::Ok);
}

TEST_F(WatcherTest, ACableMovedWhileSwitchedOffIsFound) {
	house.plug("lan2");
	house.answers = {{"lan2", dhcp()}};
	house.boot(Memory{"eth1", {}});
	house.run(110s);
	EXPECT_TRUE(house.moves.empty());
	house.run(200s);
	EXPECT_EQ(house.moves.size(), 1U);
}

// A computer in the socket labelled WAN, and the internet in another one.
TEST_F(WatcherTest, AComputerInTheWanJack) {
	house.plug("eth1");
	house.plug("lan1");
	house.answers = {{"lan1", dhcp()}};
	house.boot();
	house.run(55s);
	EXPECT_TRUE(house.moves.empty());
	house.run(60s);
	EXPECT_EQ(house.moves.size(), 1U);
}

TEST_F(WatcherTest, SwappedCablesNeedMorePatience) {
	start_working();
	house.unplug("eth1");
	house.unplug("lan3");
	house.run(5s);
	house.plug("eth1");
	house.plug("lan3");
	house.answers.erase("eth1");
	house.run(170s);
	EXPECT_TRUE(house.moves.empty());  // may be a modem that starts again
	house.run(60s);
	ASSERT_EQ(house.moves.size(), 1U);
	EXPECT_EQ(house.moves[0].second, "lan3");
}

TEST_F(WatcherTest, MovingAComputerDoesNothing) {
	start_working();
	house.now_.up = false;
	house.answers.clear();
	house.unplug("lan3");
	house.run(5s);
	house.plug("lan2");
	house.run(3600s);
	EXPECT_TRUE(house.moves.empty());
	EXPECT_EQ(status().state, State::NoSignal);
}

TEST_F(WatcherTest, UnclearAnswersMoveNothing) {
	house.plug("lan1");
	const auto expect_stay = [&](PortResult result, std::string_view reason) {
		house.answers["lan1"] = std::move(result);
		house.boot();
		house.run(3600s);
		EXPECT_TRUE(house.moves.empty());
		EXPECT_EQ(status().reason, reason);
	};
	auto result = dhcp();
	result.gateway = 0;  // a server without a way out
	expect_stay(result, "unclear");
	result = dhcp();
	result.looped = true;
	expect_stay(result, "unclear");
	result = dhcp();
	result.on_lan = true;
	expect_stay(result, "lan_conflict");
	house.now_.proto = "pppoe";  // the account is of no use there
	expect_stay(dhcp(), "unclear");
}

TEST_F(WatcherTest, SeveralAnswersMoveNothingUnlessOneIsPppoe) {
	house.plug("lan1");
	house.plug("lan2");
	house.answers = {{"lan1", dhcp()}, {"lan2", dhcp()}};
	house.boot();
	house.run(3600s);
	EXPECT_TRUE(house.moves.empty());
	EXPECT_EQ(status().reason, "several");
	house.answers["lan2"] = pppoe();
	house.run(600s);
	ASSERT_EQ(house.moves.size(), 1U);
	EXPECT_EQ(house.moves[0].second, "lan2");
}

TEST_F(WatcherTest, PppoeWithoutAnAccountMovesOnceAndIsShown) {
	house.plug("lan2");
	house.answers = {{"lan2", pppoe()}};
	house.comes_up = false;
	house.boot();
	house.run(7200s);
	EXPECT_EQ(house.moves.size(), 1U);
	EXPECT_EQ(status().state, State::Searching);
	EXPECT_EQ(status().service, Service::Pppoe);
	EXPECT_EQ(status().wan, "lan2");
	EXPECT_EQ(status().reason, "wan_answers");
}

TEST_F(WatcherTest, StaticAndForeignWansAreNeverMoved) {
	house.plug("lan2");
	house.answers = {{"lan2", dhcp()}};
	const auto expect_idle = [&](std::string_view reason) {
		house.boot();
		house.run(3600s);
		EXPECT_TRUE(house.tests.empty());
		EXPECT_EQ(status().state, State::Idle);
		EXPECT_EQ(status().reason, reason);
	};
	house.now_.proto = "static";
	expect_idle("protocol");
	house.now_.proto = "dhcp";
	house.now_.wan.clear();  // over Wi-Fi, or with a VLAN
	expect_idle("not_a_jack");
	house.now_.wan = "eth1";
	house.now_.autostart = false;
	expect_idle("stopped");
	house.now_.autostart = true;
	house.now_.known = false;
	expect_idle("unknown");
}

TEST_F(WatcherTest, BacksOffUntilACableIsPlugged) {
	house.plug("lan1");
	house.boot();
	house.run(3600s);
	ASSERT_GE(house.tests.size(), 7U);
	EXPECT_LE(house.tests.size(), 18U);
	EXPECT_EQ(house.tests[1] - house.tests[0], 10s);
	EXPECT_EQ(house.tests[2] - house.tests[1], 30s);
	EXPECT_EQ(house.tests[3] - house.tests[2], 60s);
	EXPECT_EQ(house.tests.back() - house.tests[house.tests.size() - 2], 300s);

	const auto before = house.tests.size();
	house.plug("lan2");
	house.run(20s);
	EXPECT_GT(house.tests.size(), before);
}

TEST_F(WatcherTest, WithoutAnyLinkItSleeps) {
	house.boot();
	EXPECT_EQ(house.watcher->step(house.clock), std::nullopt);
	EXPECT_EQ(status().state, State::NoSignal);
}

TEST_F(WatcherTest, ALooseCableDoesNotCauseAStorm) {
	house.plug("lan1");
	house.boot();
	house.run(60s);
	house.tests.clear();
	for (int i{0}; i < 100; ++i) {
		house.unplug("lan1");
		house.plug("lan1");
		house.run(4s);
	}
	EXPECT_FALSE(house.tests.empty());
	EXPECT_LE(house.tests.size(), 41U);
}

// Two jacks that answer by turns, neither of which ever works.
TEST_F(WatcherTest, DoesNotFlap) {
	house.plug("lan1");
	house.plug("lan2");
	house.comes_up = false;
	house.boot();
	for (int i{0}; i < 3600; i += 5) {
		const bool first{house.now_.wan != "lan1"};
		house.answers = {{first ? "lan1" : "lan2", dhcp()}};
		house.unplug("lan3");  // events all the time
		house.run(5s);
	}
	EXPECT_GE(house.moves.size(), 2U);
	EXPECT_LE(house.moves.size(), 11U);
}

TEST_F(WatcherTest, WaitsForTheSpanningTree) {
	house.plug("lan2");
	house.jack("lan2").settling = true;
	house.answers = {{"lan2", dhcp()}};
	house.boot();
	house.run(40s);
	EXPECT_TRUE(house.tests.empty());
	house.jack("lan2").settling = false;
	house.run(5s);
	EXPECT_EQ(house.moves.size(), 1U);
}

TEST_F(WatcherTest, ACableMovedDuringTheTestCancelsTheMove) {
	house.plug("lan2");
	house.answers = {{"lan2", dhcp()}};
	house.boot();
	house.during_probe = [&] {
		house.unplug("lan2");
		house.during_probe = nullptr;
	};
	house.run(3600s);
	EXPECT_EQ(house.tests.size(), 1U);
	EXPECT_TRUE(house.moves.empty());
}

TEST_F(WatcherTest, AWanThatComesUpDuringTheTestStays) {
	house.plug("eth1");
	house.plug("lan2");
	house.answers = {{"lan2", dhcp()}};
	house.boot();
	house.run(59s);
	house.during_probe = [&] { house.now_.up = true; };
	house.run(3600s);
	EXPECT_TRUE(house.moves.empty());
	EXPECT_EQ(status().state, State::Ok);
}

TEST_F(WatcherTest, AFailedMoveIsNotRepeatedAtOnce) {
	house.plug("lan2");
	house.answers = {{"lan2", dhcp()}};
	house.assign_works = false;
	house.boot();
	house.run(3600s);
	EXPECT_EQ(status().reason, "failed");
	EXPECT_LE(house.moves.size(), 14U);
	EXPECT_FALSE(status().last_change);
}

}  // namespace
}  // namespace wandetect

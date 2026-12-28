#include <gtest/gtest.h>

#include <cstdio>
#include <random>

#include "mesh/engine.hpp"

using namespace mesh;
using namespace std::chrono_literals;

namespace {

class Policy : public ::testing::Test {
protected:
	UplinkState step(std::chrono::milliseconds wait = 200ms) {
		now += wait;
		const auto state = policy.update(in, now);
		in.cable_reaches_uplink.reset();
		in.loop_detected = false;
		return state;
	}
	// Waits until the policy asks, at most as long as given, then answers.
	UplinkState answer(bool same, std::chrono::seconds patience = 11s) {
		for (const auto end = now + patience; !policy.wants_probe() && now < end;) step();
		EXPECT_TRUE(policy.wants_probe());
		in.cable_reaches_uplink = same;
		return step();
	}
	void link() { in.enabled = in.associated = in.four_address = true; }

	UplinkPolicy policy;
	UplinkInputs in;
	Time now{1h};
};

TEST_F(Policy, WithoutCable) {
	EXPECT_EQ(step(), UplinkState::off);
	in.enabled = true;
	EXPECT_EQ(step(), UplinkState::connecting);
	in.associated = true;
	EXPECT_EQ(step(), UplinkState::connecting);
	in.four_address = true;
	EXPECT_EQ(step(), UplinkState::active);
	EXPECT_FALSE(policy.wants_probe());
	in.associated = false;
	EXPECT_EQ(step(), UplinkState::connecting);
}

TEST_F(Policy, NewCableLeavesAtOnceAndNeedsAnAnswer) {
	link();
	EXPECT_EQ(step(), UplinkState::active);
	in.cable_connected = true;
	in.cable_reaches_uplink = false;  // from before the cable
	EXPECT_EQ(step(), UplinkState::checking);
	EXPECT_EQ(answer(false), UplinkState::active);
	EXPECT_FALSE(policy.wants_probe());
}

TEST_F(Policy, LooksASecondTimeAfterJoining) {
	link();
	in.cable_connected = true;
	step();
	ASSERT_EQ(answer(false), UplinkState::active);
	const auto joined = now;
	while (step() == UplinkState::active) ASSERT_LT(now - joined, 16s);
	EXPECT_GE(now - joined, 5s);
	EXPECT_TRUE(policy.wants_probe());
	EXPECT_EQ(answer(false), UplinkState::active);
	// Once more, long enough for the switches at the other end to find the way again.
	const auto rejoined = now;
	while (step(1s) == UplinkState::active) ASSERT_LT(now - rejoined, 362s);
	EXPECT_GE(now - rejoined, 300s);
	const auto left = now;
	while (answer(false) != UplinkState::active) step(3s);
	EXPECT_GE(now - left, 50s);
	EXPECT_LT(now - left, 60s);
	for (int i = 0; i < 3600; ++i) ASSERT_EQ(step(1s), UplinkState::active);  // and then no more
	const auto change = now;
	in.port_settling = true;
	step();
	in.port_settling = false;
	ASSERT_EQ(answer(false), UplinkState::active);
	while (step() == UplinkState::active) ASSERT_LT(now - change, 30s);
	EXPECT_EQ(answer(true), UplinkState::standby);
}

TEST_F(Policy, SecondCableShowsAsSettling) {
	link();
	in.cable_connected = true;
	step();
	ASSERT_EQ(answer(false), UplinkState::active);
	in.port_settling = true;
	in.cable_reaches_uplink = false;  // answers a question about the first one
	EXPECT_EQ(step(), UplinkState::checking);
	in.port_settling = false;
	EXPECT_EQ(step(), UplinkState::checking);
	EXPECT_EQ(answer(true), UplinkState::standby);
}

TEST_F(Policy, StandbyAsksAgainAndOutlastsAnInterruption) {
	link();
	in.cable_connected = true;
	step();
	ASSERT_EQ(answer(true), UplinkState::standby);
	EXPECT_FALSE(policy.wants_probe());
	EXPECT_EQ(step(59s), UplinkState::standby);
	EXPECT_FALSE(policy.wants_probe());
	EXPECT_EQ(step(31s), UplinkState::standby);
	EXPECT_TRUE(policy.wants_probe());
	// Spanning tree further away starts over: no way through the cable for 40 s.
	for (int i = 0; i < 10; ++i) {
		ASSERT_EQ(answer(false), UplinkState::standby);
		ASSERT_EQ(step(4s), UplinkState::standby);
	}
	EXPECT_EQ(answer(true), UplinkState::standby);
	EXPECT_FALSE(policy.wants_probe());
	// One denial long ago does not count.
	step(91s);
	const auto cut = now;
	while (answer(false) == UplinkState::standby) step(4s);
	EXPECT_EQ(step(), UplinkState::active);
	EXPECT_GE(now - cut, 50s);
	EXPECT_LT(now - cut, 60s);
	in.cable_connected = false;
	EXPECT_EQ(step(), UplinkState::active);
}

// Seen on real units: another bridge had closed the cable because of us, so it
// needs half a minute without us before the answer can come through.
TEST_F(Policy, LongLookFindsACableThatSpanningTreeHadClosed) {
	link();
	in.cable_connected = true;
	step();
	ASSERT_EQ(answer(false), UplinkState::active);
	std::optional<Time> out;
	auto state = UplinkState::active;
	for (const auto end = now + 500s; state != UplinkState::standby && now < end;) {
		if (state == UplinkState::active) {
			out.reset();
		} else if (!out) {
			out = now;
		}
		if (policy.wants_probe()) in.cable_reaches_uplink = out && now - *out >= 30s;
		state = step(3s);
	}
	EXPECT_EQ(state, UplinkState::standby);
}

TEST_F(Policy, LoopBlocksLongerEachTime) {
	link();
	step();
	for (const auto expected : {60s, 120s, 240s, 480s, 600s, 600s}) {
		in.loop_detected = true;
		EXPECT_EQ(step(), UplinkState::blocked);
		EXPECT_EQ(step(expected - 1s), UplinkState::blocked);
		EXPECT_EQ(step(61s), UplinkState::active);  // up to a minute longer, not the same for everybody
	}
	step(661s);
	in.loop_detected = true;
	step();
	EXPECT_EQ(step(120s), UplinkState::active);
}

// Two agents joined by a cable, both with an uplink to the controller, start at
// the same moment. A probe finds the other one only if that is connected already.
TEST(TwoAgents, OneOfThemStaysOut) {
	int loops{0};
	for (std::uint32_t seed = 0; seed < 500; ++seed) {
		struct Side {
			UplinkPolicy policy;
			UplinkState state{UplinkState::off};
			std::optional<Time> probe{};  // since when
			bool found{false};
			std::optional<Time> bridged{};  // joining takes a second
		};
		std::mt19937 dice{seed};
		Side sides[2]{{UplinkPolicy{static_cast<std::uint32_t>(dice())}}, {UplinkPolicy{static_cast<std::uint32_t>(dice())}}};
		Time now{1h};
		const auto start = now;
		std::chrono::milliseconds looped{0};
		std::optional<Time> loop_since;
		while (now - start < 20min) {
			now += 200ms;
			const bool loop = sides[0].bridged && sides[1].bridged && now >= *sides[0].bridged && now >= *sides[1].bridged;
			if (loop) {
				looped += 200ms;
				if (!loop_since) loop_since = now;
			} else {
				loop_since.reset();
			}
			for (int i = 0; i < 2; ++i) {
				auto& side = sides[i];
				const auto& other = sides[1 - i];
				UplinkInputs in;
				in.enabled = in.associated = in.four_address = in.cable_connected = true;
				in.loop_detected = loop && now - *loop_since >= 2s;
				if (side.probe) {
					side.found = side.found || (other.bridged && now >= *other.bridged);
					if (now - *side.probe >= 3s) {
						in.cable_reaches_uplink = side.found;
						side.probe.reset();
					}
				}
				side.state = side.policy.update(in, now);
				if (side.state != UplinkState::active) side.bridged.reset();
				if (side.state == UplinkState::active && !side.bridged) side.bridged = now + 1s;
				if (side.policy.wants_probe() && !side.probe) side.probe = now, side.found = false;
			}
		}
		const auto states = std::pair{sides[0].state, sides[1].state};
		EXPECT_TRUE((states == std::pair{UplinkState::active, UplinkState::standby}) || (states == std::pair{UplinkState::standby, UplinkState::active}))
		    << seed;
		EXPECT_LE(looped, 15s) << seed;
		loops += looped > 0ms ? 1 : 0;
	}
	std::printf("a loop for a moment in %d of 500 starts\n", loops);
	EXPECT_LT(loops, 400);
}

TEST_F(Policy, SwitchingOffAndOnDoesNotEndABlock) {
	link();
	in.loop_detected = true;
	step();
	in.enabled = false;
	EXPECT_EQ(step(), UplinkState::off);
	in.enabled = true;
	EXPECT_EQ(step(), UplinkState::blocked);
}

TEST(PolicyProperty, ActiveOnlyWhenItIsSafe) {
	int active{0};
	for (std::uint32_t seed = 0; seed < 300; ++seed) {
		std::mt19937 dice{seed};
		const auto chance = [&dice](unsigned percent) { return dice() % 100 < percent; };
		UplinkPolicy policy{seed + 1};
		UplinkInputs in;
		bool had_cable{false}, had_link{false};
		std::optional<bool> last;  // answer newer than the last change
		Time now{1h};
		Time loop_at{};
		for (int i = 0; i < 1000; ++i) {
			now += std::chrono::milliseconds{dice() % (chance(5) ? 100000 : 1000)};
			if (chance(4)) in.enabled = !in.enabled;
			if (chance(in.associated ? 3 : 40)) in.associated = !in.associated;
			if (chance(in.four_address ? 3 : 40)) in.four_address = !in.four_address;
			if (chance(6)) in.cable_connected = !in.cable_connected;
			in.port_settling = chance(5);  // often for one update only: a second cable
			in.loop_detected = chance(1);
			in.cable_reaches_uplink = chance(30) ? std::optional{chance(30)} : std::nullopt;

			const bool link = in.associated && in.four_address;
			if (!link || !had_link || (in.cable_connected && !had_cable) || in.port_settling || in.loop_detected) {
				last.reset();
			} else if (in.cable_reaches_uplink) {
				last = in.cable_reaches_uplink;
			}
			had_link = link;
			had_cable = in.cable_connected;
			if (in.loop_detected) loop_at = now;

			if (policy.update(in, now) != UplinkState::active) continue;
			++active;
			ASSERT_TRUE(in.enabled && in.associated && in.four_address && !in.loop_detected && !in.port_settling) << seed << " " << i;
			ASSERT_TRUE(loop_at == Time{} || now - loop_at >= 60s) << seed << " " << i;
			ASSERT_TRUE(!in.cable_connected || last == false) << seed << " " << i;
			ASSERT_FALSE(policy.wants_probe());
		}
	}
	EXPECT_GT(active, 5000);
}

}  // namespace

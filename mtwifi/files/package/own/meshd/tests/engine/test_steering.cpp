#include <gtest/gtest.h>

#include <algorithm>
#include <utility>

#include "steering.hpp"

using namespace mesh;
using namespace std::chrono_literals;

namespace {

constexpr MacAddr mac(std::uint8_t last) { return MacAddr{{2, 0, 0, 0, 0, last}}; }
constexpr MacAddr kPhone = mac(1), kHere = mac(10), kThere = mac(20), kNodeA = mac(100), kNodeB = mac(200);

class SteeringTest : public ::testing::Test {
protected:
	SteeringTest() {
		settings.enabled = true;
		settings.dry_run = false;
		steering.set(settings);
	}
	// One second at a time, with a reading every ten.
	void run(std::chrono::seconds duration) {
		for (const auto end = now + duration; now < end;) {
			now += 1s;
			for (auto& action : steering.tick(clients, targets, now)) actions.push_back(std::move(action));
			if (dbm && now.time_since_epoch() % 10s == 0s) steering.signal(kPhone, clients.at(0).bssid, *dbm, now);
			answer();
		}
	}
	void answer() {
		for (; answered < actions.size(); ++answered) {
			const auto& action = actions[answered];
			if (std::holds_alternative<Steering::AskCapability>(action) && btm) steering.capability(kPhone, *btm, now);
			if (std::holds_alternative<Steering::AskBeacon>(action) && target_dbm) steering.beacon(kPhone, kThere, *target_dbm, now);
			if (std::holds_alternative<Steering::Move>(action) && follows) clients[0].bssid = kThere, clients[0].node = kNodeB;
		}
	}
	template <class T>
	[[nodiscard]] std::size_t count() const {
		return static_cast<std::size_t>(std::ranges::count_if(actions, [](const auto& action) { return std::holds_alternative<T>(action); }));
	}

	SteeringSettings settings;
	Steering steering{{}};
	std::vector<Steering::Client> clients{{kPhone, kNodeA, kHere, "Home", false}};
	std::vector<Steering::Target> targets{{kNodeA, kHere, "Home", 115, 36}, {kNodeB, kThere, "Home", 115, 44}};
	std::vector<Steering::Action> actions;
	std::size_t answered{0};
	std::optional<int> dbm{-80}, target_dbm{-60};
	std::optional<bool> btm{true};
	bool follows{true};
	Time now{1h};
};

TEST_F(SteeringTest, OffByDefault) {
	steering.set({});
	run(300s);
	EXPECT_TRUE(actions.empty());
}

TEST_F(SteeringTest, MovesAWeakClientOnce) {
	run(20s);
	EXPECT_EQ(count<Steering::Move>(), 0U);
	run(20s);
	ASSERT_EQ(count<Steering::Move>(), 1U);
	const auto log = steering.log(now);
	ASSERT_EQ(log.size(), 1U);
	EXPECT_EQ(log[0].station, kPhone);
	EXPECT_EQ(log[0].from, kHere);
	EXPECT_EQ(log[0].to, kThere);
	EXPECT_EQ(log[0].result, "成功");
	// Weak there as well and the first place better now: still quiet.
	target_dbm.reset();
	run(250s);
	EXPECT_EQ(count<Steering::Move>(), 1U);
}

TEST_F(SteeringTest, NeedsToBeWeakAllTheTime) {
	for (int i = 0; i < 20; ++i) {
		dbm = i % 2 == 0 ? -80 : -60;
		run(10s);
	}
	EXPECT_TRUE(actions.empty());
}

TEST_F(SteeringTest, NoBlindMoves) {
	target_dbm.reset();
	run(600s);
	EXPECT_EQ(count<Steering::Move>(), 0U);
	EXPECT_GE(count<Steering::AskBeacon>(), 8U);
	EXPECT_LE(count<Steering::AskBeacon>(), 10U);  // at most one a minute
}

TEST_F(SteeringTest, StationsThatCannotMeasureAreSeldomAsked) {
	target_dbm.reset();
	run(40s);
	ASSERT_EQ(count<Steering::AskBeacon>(), 1U);
	steering.beacon_unsupported(kPhone, now);
	run(59min);
	EXPECT_EQ(count<Steering::AskBeacon>(), 1U);
	// Another access point may offer more.
	clients[0].bssid = mac(11);
	run(60s);
	EXPECT_EQ(count<Steering::AskBeacon>(), 2U);
	steering.beacon_unsupported(kPhone, now);
	run(58min);
	EXPECT_EQ(count<Steering::AskBeacon>(), 2U);
	run(4min);
	EXPECT_GE(count<Steering::AskBeacon>(), 3U);
}

TEST_F(SteeringTest, TargetHasToBeClearlyBetter) {
	target_dbm = -71;
	run(300s);
	EXPECT_EQ(count<Steering::Move>(), 0U);
	target_dbm = -70;
	run(120s);
	EXPECT_EQ(count<Steering::Move>(), 1U);
}

TEST_F(SteeringTest, LeavesOthersAlone) {
	clients[0].is_backhaul = true;
	run(120s);
	EXPECT_TRUE(actions.empty());
	clients[0].is_backhaul = false;
	btm = false;
	run(120s);
	EXPECT_EQ(count<Steering::AskCapability>(), 1U);
	EXPECT_EQ(actions.size(), 1U);
}

TEST_F(SteeringTest, OnlyTheSameNetworkOnAnotherDevice) {
	targets[1].ssid = "Guest";
	run(120s);
	targets[1].ssid = "Home";
	targets[1].node = kNodeA;
	run(120s);
	EXPECT_TRUE(actions.empty());
}

// kHere is 2.4 GHz and kThere is 5 GHz of the same device.
class BandSteeringTest : public SteeringTest {
protected:
	BandSteeringTest() {
		settings.bands = true;
		steering.set(settings);
		targets = {{kNodeA, kHere, "Home", 81, 6}, {kNodeA, kThere, "Home", 115, 44}};
		dbm = -50;
	}
};

TEST_F(BandSteeringTest, StrongClientGoesTo5Ghz) {
	run(60s);
	ASSERT_EQ(count<Steering::Move>(), 1U);
	EXPECT_EQ(steering.log(now).at(0).to, kThere);
}

TEST_F(BandSteeringTest, OnlyWhenWantedAndGoodThere) {
	target_dbm = -68;
	run(300s);
	EXPECT_EQ(count<Steering::Move>(), 0U);
	target_dbm = -50;
	settings.bands = false;
	steering.set(settings);
	run(300s);
	EXPECT_EQ(count<Steering::Move>(), 0U);
}

TEST_F(BandSteeringTest, NotFromAMiddlingSignal) {
	dbm = -61;
	run(300s);
	EXPECT_TRUE(actions.empty());
}

TEST_F(BandSteeringTest, StaysOn5Ghz) {
	std::swap(targets[0].channel, targets[1].channel);
	run(300s);
	EXPECT_TRUE(actions.empty());
}

TEST_F(BandSteeringTest, WeakOn5GhzGoesTo2Ghz) {
	std::swap(targets[0].channel, targets[1].channel);
	dbm = -80;
	target_dbm = -65;
	run(60s);
	EXPECT_EQ(count<Steering::Move>(), 1U);
}

TEST_F(BandSteeringTest, DevicesWithout5GhzAreSeldomAsked) {
	target_dbm.reset();
	run(3600s);
	EXPECT_EQ(count<Steering::Move>(), 0U);
	EXPECT_GE(count<Steering::AskBeacon>(), 5U);
	EXPECT_LE(count<Steering::AskBeacon>(), 8U);
}

TEST_F(SteeringTest, DryRunOnlyWritesDown) {
	settings.dry_run = true;
	steering.set(settings);
	run(250s);
	EXPECT_EQ(count<Steering::Move>(), 0U);
	EXPECT_EQ(steering.log(now).size(), 1U);
}

TEST_F(SteeringTest, WaitsLongerAfterEachFailure) {
	follows = false;
	std::vector<Time> moves;
	std::size_t seen{0};
	for (int i = 0; i < 8 * 3600; ++i) {
		run(1s);
		for (; seen < actions.size(); ++seen)
			if (std::holds_alternative<Steering::Move>(actions[seen])) moves.push_back(now);
		if (actions.size() > 1000) break;
	}
	ASSERT_GE(moves.size(), 6U);
	EXPECT_GE(moves[1] - moves[0], 600s);
	EXPECT_GE(moves[2] - moves[1], 1200s);
	EXPECT_GE(moves[3] - moves[2], 2400s);
	EXPECT_GE(moves[4] - moves[3], 4800s);
	EXPECT_GE(moves[5] - moves[4], 4800s);
	EXPECT_LE(moves[5] - moves[4], 4900s);
}

TEST_F(SteeringTest, RefusalEndsTheAttempt) {
	follows = false;
	run(35s);
	ASSERT_EQ(count<Steering::Move>(), 1U);
	steering.btm_status(kPhone, 6, now);
	EXPECT_NE(steering.log(now)[0].result.find("6"), std::string::npos);
}

TEST_F(SteeringTest, QuietTimeSurvivesLeaving) {
	follows = false;
	run(35s);
	ASSERT_EQ(count<Steering::Move>(), 1U);
	const auto away = std::exchange(clients, {});
	dbm.reset();
	run(120s);
	clients = away;
	dbm = -80;
	run(120s);
	EXPECT_EQ(count<Steering::Move>(), 1U);
}

TEST_F(SteeringTest, ForgetsClientsAndLimitsTheLog) {
	settings.dry_run = true;
	settings.quiet_time = 1s;
	steering.set(settings);
	run(2h);
	EXPECT_EQ(steering.log(now).size(), 50U);
	clients.clear();
	dbm.reset();
	for (int i = 0; i < 5000; ++i) {
		const auto number = static_cast<std::uint32_t>(i);
		clients = {{MacAddr{{6, 0, 0, 0, static_cast<std::uint8_t>(number >> 8U), static_cast<std::uint8_t>(number)}}, kNodeA, kHere, "Home", false}};
		now += 1s;
		(void)steering.tick(clients, targets, now);
	}
	EXPECT_LE(steering.tracked(), 62U);
}

}  // namespace

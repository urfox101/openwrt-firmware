#include <gtest/gtest.h>

#include "fake_uplink.hpp"
#include "platform/uplink_driver.hpp"

using namespace mesh;
using namespace mesh::platform;
using namespace std::chrono_literals;

namespace {

struct UplinkDriverTest : testing::Test {
	FakeUplink uplink;
	UplinkInputs seen;
	UplinkDriver::Decision decision;
	UplinkDriver driver{uplink, [this](const UplinkInputs& inputs, Time) {
		                    seen = inputs;
		                    return decision;
	                    }};
	Time now{};
	void tick(bool cable_plugged = false, bool enabled = true) {
		now += 200ms;
		driver.tick(enabled, cable_plugged, now);
	}
};

}  // namespace

TEST_F(UplinkDriverTest, OnlyActiveIsBridged) {
	for (const auto state : {UplinkState::off, UplinkState::connecting, UplinkState::checking, UplinkState::standby, UplinkState::blocked}) {
		uplink.is_bridged = true;
		decision = {state, false};
		tick();
		EXPECT_FALSE(uplink.is_bridged);
	}
	decision = {UplinkState::active, false};
	tick();
	EXPECT_TRUE(uplink.is_bridged);
	const int calls{uplink.bridge_calls};
	tick();
	EXPECT_EQ(uplink.bridge_calls, calls) << "nothing to do";
}

TEST_F(UplinkDriverTest, FailedBridgingIsRepeated) {
	uplink.works = false;
	decision = {UplinkState::active, false};
	tick();
	tick();
	EXPECT_EQ(uplink.bridge_calls, 2);
	uplink.works = true;
	tick();
	EXPECT_TRUE(uplink.is_bridged);
}

TEST_F(UplinkDriverTest, OneProbeAtATimeAndItsAnswerOnce) {
	decision = {UplinkState::checking, true};
	tick();
	tick();
	EXPECT_EQ(uplink.probes, 1);
	EXPECT_FALSE(seen.cable_reaches_uplink);
	uplink.answer = false;
	decision.wants_probe = false;
	tick();
	EXPECT_EQ(seen.cable_reaches_uplink, false);
	tick();
	EXPECT_FALSE(seen.cable_reaches_uplink);
}

TEST_F(UplinkDriverTest, AnswerFromBeforeACableChangeIsDropped) {
	decision = {UplinkState::checking, true};
	tick();
	tick(true);
	EXPECT_TRUE(seen.port_settling);
	uplink.answer = false;
	tick();
	EXPECT_FALSE(seen.cable_reaches_uplink);
	EXPECT_EQ(uplink.probes, 2) << "asks again";
	uplink.answer = false;
	tick();
	EXPECT_EQ(seen.cable_reaches_uplink, false);
}

TEST_F(UplinkDriverTest, AnswerIsDroppedAfterALostAssociation) {
	decision = {UplinkState::checking, true};
	tick();
	uplink.is_associated = false;
	tick();
	uplink.is_associated = true;
	uplink.answer = false;
	tick();
	EXPECT_FALSE(seen.cable_reaches_uplink);
}

TEST_F(UplinkDriverTest, SilentProbeIsRepeated) {
	decision = {UplinkState::checking, true};
	for (int i{0}; i < 60; ++i) tick();
	EXPECT_EQ(uplink.probes, 2);
}

TEST_F(UplinkDriverTest, AsksForTheConnectionAgain) {
	uplink.is_associated = false;
	for (int i{0}; i < 5 * 85; ++i) tick();
	EXPECT_EQ(uplink.reconnects, 2);
	uplink.is_associated = true;
	for (int i{0}; i < 5 * 85; ++i) tick();
	EXPECT_EQ(uplink.reconnects, 2);
	uplink.is_associated = false;
	for (int i{0}; i < 5 * 85; ++i) tick(false, false);
	EXPECT_EQ(uplink.reconnects, 2) << "switched off";
	EXPECT_FALSE(seen.enabled);
	EXPECT_FALSE(seen.associated);
}

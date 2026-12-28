#include <gtest/gtest.h>

#include <memory>

#include "fake_uplink.hpp"
#include "platform/agent_uplink.hpp"
#include "platform/backhaul.hpp"

using namespace mesh;
using namespace mesh::platform;
using namespace std::chrono_literals;

namespace {

const UplinkTarget kTarget{MacAddr{{2, 0, 0, 0, 0, 1}}, 36};
const BssConfig kNetwork{"mesh-123456", Security::wpa2, "a long random key", false, true};
const std::map<Band, UplinkTarget> kTold{{Band::ghz5, kTarget}};

struct AgentUplinkTest : testing::Test {
	static UciPackage wireless(bool uplink, bool repeater) {
		std::string text{"config wifi-device 'radio'\n\toption band '5g'\n\toption channel '36'\n"};
		if (uplink) {
			text +=
			    "config wifi-iface 'meshd_uplink'\n\toption mode 'sta'\n\toption device 'radio'\n\toption bssid '02:00:00:00:00:01'\n"
			    "\toption ssid 'mesh-123456'\n\toption encryption 'psk2'\n\toption key 'a long random key'\n";
		}
		if (repeater) text += "config wifi-iface 'repeater'\n\toption mode 'sta'\n";
		return *parse_uci(text);
	}
	void start(bool with_uplink, bool repeater) {
		file = wireless(with_uplink, repeater);
		saved = with_uplink ? target_text(Band::ghz5, kTarget) : std::string{};
		const auto policy = [](const UplinkInputs& inputs, Time) {
			return UplinkDriver::Decision{inputs.enabled ? UplinkState::active : UplinkState::off, false};
		};
		uplink = std::make_unique<AgentUplink>(control, policy, files(), Band::ghz5, file, saved, now, AgentUplink::OnDemand{});
	}
	AgentUplink::Files files() {
		return {[this] { return file; }, [this](const std::string& text) { saved = text; }, [this](const std::string& text) { saved_network = text; }};
	}
	void change(bool with_uplink, bool repeater) {
		file = wireless(with_uplink, repeater);
		uplink->wireless_changed(file, now);
	}
	void tick(const std::map<Band, UplinkTarget>& told = {}) { uplink->tick(told, reachable, false, now += 1s); }

	FakeUplink control;
	UciPackage file;
	std::string saved, saved_network;
	bool reachable{true};
	std::unique_ptr<AgentUplink> uplink;
	Time now{};
};

}  // namespace

TEST_F(AgentUplinkTest, ContinuesAfterARestart) {
	start(true, false);
	tick();
	EXPECT_EQ(control.target, kTarget);
	EXPECT_EQ(control.backhaul, kNetwork);
	EXPECT_TRUE(control.is_bridged);
	EXPECT_EQ(control.disabled, 0);
}

TEST_F(AgentUplinkTest, UnknownAccessPointIsNotJoined) {
	file = wireless(true, false);
	uplink = std::make_unique<AgentUplink>(
	    control, [](const UplinkInputs&, Time) { return UplinkDriver::Decision{}; }, files(), Band::ghz5, file, "", now, AgentUplink::OnDemand{});
	tick();
	EXPECT_EQ(control.disabled, 1);
	EXPECT_EQ(control.configured, 0);
}

// Both use the same interface, and the driver scripts would take ours.
TEST_F(AgentUplinkTest, RepeaterModeSwitchedOnTakesOver) {
	start(true, false);
	tick();
	ASSERT_TRUE(control.is_bridged);
	change(true, true);
	EXPECT_EQ(control.disabled, 1) << "at once";
	EXPECT_FALSE(control.is_bridged);
	EXPECT_FALSE(uplink->allowed());
	const int calls{control.configured};
	for (int i{0}; i < 5; ++i) tick(kTold);
	change(false, true);
	EXPECT_EQ(control.configured, calls);
	EXPECT_EQ(control.disabled, 1);
	EXPECT_FALSE(control.is_bridged);

	change(false, false);
	tick();
	EXPECT_EQ(control.configured, calls + 1) << "back with what was known";
	EXPECT_EQ(control.target, kTarget);
	EXPECT_TRUE(control.is_bridged);
}

TEST_F(AgentUplinkTest, StartsInRepeaterMode) {
	start(true, true);
	EXPECT_EQ(control.disabled, 1);
	tick(kTold);
	EXPECT_EQ(control.configured, 0);
	change(false, false);
	tick();
	EXPECT_EQ(control.configured, 1);
}

TEST_F(AgentUplinkTest, ForgetsTheControllerWithItsAccessPoint) {
	start(true, false);
	tick();
	uplink->forget();
	tick();
	EXPECT_EQ(control.disabled, 1);
	EXPECT_FALSE(control.is_bridged);
	EXPECT_EQ(saved, "");
	for (int i{0}; i < 100; ++i) tick();
	EXPECT_EQ(control.configured, 1) << "only until somebody joins again";
}

// Each configure() with something new restarts Wi-Fi.
TEST_F(AgentUplinkTest, NewMainNetworkDoesNotTouchTheUplink) {
	start(false, false);
	uplink->set_backhaul(kNetwork);
	tick();
	EXPECT_EQ(control.configured, 0);
	tick(kTold);
	EXPECT_EQ(control.configured, 1);
	change(true, false);
	uplink->set_backhaul(kNetwork);
	for (int i{0}; i < 5; ++i) tick(kTold);
	EXPECT_EQ(control.configured, 1);
}

TEST_F(AgentUplinkTest, RepeatsWhenItNeverConnects) {
	start(true, false);
	tick();
	control.is_associated = false;
	for (int i{0}; i < 9 * 60; ++i) tick();
	EXPECT_EQ(control.configured, 1);
	for (int i{0}; i < 2 * 60; ++i) tick();
	EXPECT_EQ(control.configured, 2);
	control.is_associated = true;
	for (int i{0}; i < 60 * 60; ++i) tick();
	EXPECT_EQ(control.configured, 2);
}

// On demand: the uplink takes the radio to the channel of the controller, so it is
// there only without a cable.
struct OnDemandTest : AgentUplinkTest {
	void begin(bool with_uplink, bool cable, bool known = true) {
		file = wireless(with_uplink, false);
		saved = known ? target_text(Band::ghz5, kTarget) : std::string{};
		saved_network = known ? backhaul_text(kNetwork) : std::string{};
		control.cable = cable;
		const auto policy = [this](const UplinkInputs& inputs, Time) {
			const auto state = !inputs.enabled             ? UplinkState::off
			                   : !inputs.associated        ? UplinkState::connecting
			                   : !inputs.cable_connected   ? UplinkState::active
			                   : cable_leads_to_controller ? UplinkState::standby
			                                               : UplinkState::active;
			return UplinkDriver::Decision{state, false};
		};
		uplink = std::make_unique<AgentUplink>(control, policy, files(), Band::ghz5, file, saved, now, AgentUplink::OnDemand{true, saved_network});
	}
	void run(int seconds, const std::map<Band, UplinkTarget>& told = {}) {
		for (int i{0}; i < seconds; ++i) tick(told);
	}
	bool cable_leads_to_controller{true};
};

TEST_F(OnDemandTest, RestsWithACableAndStartsWithout) {
	begin(false, true);
	run(3600);
	EXPECT_EQ(control.configured, 0);
	EXPECT_EQ(control.disabled, 0) << "nothing to switch off, no restart of Wi-Fi";
	EXPECT_EQ(uplink->state(), UplinkState::standby);
	EXPECT_FALSE(uplink->target());

	control.cable = false;
	run(4);
	EXPECT_EQ(control.configured, 0) << "a cable that is only moved";
	run(4);
	EXPECT_EQ(control.configured, 1);
	EXPECT_EQ(control.target, kTarget);
	EXPECT_EQ(control.backhaul, kNetwork);
	EXPECT_TRUE(control.is_bridged);
	EXPECT_EQ(uplink->state(), UplinkState::active);

	control.cable = true;
	run(50);
	EXPECT_EQ(control.disabled, 0) << "not before the cable has proven itself";
	EXPECT_FALSE(control.is_bridged);
	run(20);
	EXPECT_EQ(control.disabled, 1);
	run(3600);
	EXPECT_EQ(control.configured, 1);
	EXPECT_EQ(control.disabled, 1);
	EXPECT_EQ(uplink->state(), UplinkState::standby);
}

TEST_F(OnDemandTest, ShortInterruptionsDoNotAddUp) {
	begin(false, true);
	for (int i{0}; i < 100; ++i) {
		control.cable = false;
		run(3);
		control.cable = true;
		run(2);
	}
	EXPECT_EQ(control.configured, 0);
}

TEST_F(OnDemandTest, RestartWithoutACable) {
	begin(false, false);
	run(8);
	EXPECT_EQ(control.configured, 1);
	EXPECT_EQ(control.target, kTarget);
	EXPECT_EQ(control.backhaul, kNetwork);
}

// An uplink from before the setting, or from before a restart.
TEST_F(OnDemandTest, PutsAwayAnUplinkInUse) {
	begin(true, true);
	run(5);
	EXPECT_EQ(control.disabled, 0);
	run(70);
	EXPECT_EQ(control.disabled, 1);
	EXPECT_EQ(saved, target_text(Band::ghz5, kTarget));
	EXPECT_EQ(saved_network, backhaul_text(kNetwork));
}

// A computer on the port, or a cable into nowhere.
TEST_F(OnDemandTest, CableWithoutTheController) {
	begin(false, true);
	cable_leads_to_controller = false;
	reachable = false;
	run(110);
	EXPECT_EQ(control.configured, 0);
	run(20);
	EXPECT_EQ(control.configured, 1);
	reachable = true;  // through the uplink
	run(3600);
	EXPECT_EQ(control.disabled, 0) << "must not cut itself off";
	EXPECT_TRUE(control.is_bridged);
}

TEST_F(OnDemandTest, NeverConnectedButTheCableWorksAgain) {
	begin(false, false);
	control.is_associated = false;
	run(10);
	ASSERT_EQ(control.configured, 1);
	control.cable = true;
	run(200);
	EXPECT_EQ(control.disabled, 0) << "the controller may have been heard before that";
	run(60);
	EXPECT_EQ(control.disabled, 1);
}

TEST_F(OnDemandTest, RemembersWhatTheControllerTells) {
	begin(false, true, false);
	run(5);
	EXPECT_EQ(uplink->state(), UplinkState::off) << "nothing known yet";
	uplink->set_backhaul(kNetwork);
	run(5, kTold);
	EXPECT_EQ(control.configured, 0);
	EXPECT_EQ(saved, target_text(Band::ghz5, kTarget));
	EXPECT_EQ(saved_network, backhaul_text(kNetwork));
	const UplinkTarget moved{kTarget.bssid, 149};
	run(5, {{Band::ghz5, moved}});
	EXPECT_EQ(saved, target_text(Band::ghz5, moved));
	control.cable = false;
	run(8);
	EXPECT_EQ(control.target, moved);

	uplink->forget();
	run(5);
	EXPECT_EQ(saved, "");
	EXPECT_EQ(saved_network, "");
	EXPECT_EQ(control.disabled, 1);
}

#include <gtest/gtest.h>

#include "platform/control_protocol.hpp"
#include "platform/status.hpp"

using namespace mesh;
using namespace mesh::platform;

TEST(Status, Driver) {
	EXPECT_EQ(driver_state("0", "0"), DriverState::off);
	EXPECT_EQ(driver_state("3", "0"), DriverState::restart_needed);
	EXPECT_EQ(driver_state("0", "3"), DriverState::restart_needed);
	EXPECT_EQ(driver_state("3", "3"), DriverState::ready);
	EXPECT_EQ(driver_state("", "3"), DriverState::unknown);
	EXPECT_EQ(driver_state("1", "1"), DriverState::unknown);
}

TEST(Status, MapMode) {
	EXPECT_EQ(map_mode_of("Default\nMapMode=3\nMapEnable=0\n"), "3");
	EXPECT_EQ(map_mode_of("MapMode=0"), "0");
	EXPECT_EQ(map_mode_of("OtherMapMode=3\n"), "");
	EXPECT_EQ(map_mode_of("MapMode=0\nMapMode=3\n"), "");
	EXPECT_EQ(map_mode_of(""), "");
}

TEST(Status, NeverShowsKeys) {
	StatusInput input;
	input.controller = true;
	input.networks = {{"Home", Security::wpa3, "very-secret", true, true}};
	input.config.networks = input.networks;
	const auto text = status_json(input);
	EXPECT_TRUE(reply_ok(text));
	EXPECT_EQ(text.find("very-secret"), std::string::npos);
	EXPECT_EQ(text.find("key"), std::string::npos);
	EXPECT_NE(text.find(R"({"ssid":"Home","security":"wpa3","fronthaul":true,"backhaul":true})"), std::string::npos);
	EXPECT_NE(text.find(R"("agent":null)"), std::string::npos);
}

TEST(Status, UntrustedTextStaysOneLineOfJson) {
	StatusInput input;
	AgentStatus agent;
	agent.state = AgentState::waiting_for_approval;
	agent.controller = MacAddr{{2, 0, 0, 0, 0, 1}};
	agent.uplinks = {{Band::ghz5, {MacAddr{{2, 0, 0, 0, 0, 9}}, 36}}};
	input.agent = agent;
	NodeStatus node;
	node.name = "a\"},\n\xFF";
	node.radios.push_back({MacAddr{{2, 0, 0, 0, 0, 2}}, Band::ghz5, 36, 40});
	node.networks.push_back({MacAddr{{2, 0, 0, 0, 0, 3}}, std::string{"x\0y", 3}});
	node.clients.push_back({MacAddr{{2, 0, 0, 0, 0, 4}}, MacAddr{{2, 0, 0, 0, 0, 3}}, -60, 100, 50, 7});
	input.nodes = {node};
	input.steering_log = {{5, MacAddr{{2, 0, 0, 0, 0, 4}}, {}, {}, "成功"}};
	input.ports = {Port{"lan1", {}, 1, false, {}, false, 0}, Port{"rax0", {}, 0x108, true, {}, false, 36}};
	const auto text = status_json(input);
	EXPECT_EQ(text.find('\n'), std::string::npos);
	EXPECT_EQ(text.find('\0'), std::string::npos);
	EXPECT_NE(text.find("a\\\"},\\u000a\xEF\xBF\xBD"), std::string::npos);
	EXPECT_NE(text.find(R"("ssid":"x\u0000y")"), std::string::npos);
	EXPECT_NE(text.find(R"("state":"waiting-for-approval","controller":"02:00:00:00:00:01")"), std::string::npos);
	EXPECT_NE(text.find(R"("signal":-60)"), std::string::npos);
	EXPECT_NE(text.find(R"("uplinks":{"5g":{"bssid":"02:00:00:00:00:09","channel":36}})"), std::string::npos);
}

TEST(Status, ControllersToChooseFrom) {
	StatusInput input;
	AgentStatus agent;
	agent.state = AgentState::waiting_for_confirmation;
	agent.controllers = {{MacAddr{{2, 0, 0, 0, 0, 1}}, "a\"b"}};
	input.agent = agent;
	const auto text = status_json(input);
	EXPECT_NE(text.find(R"("state":"waiting-for-confirmation","controller":null)"), std::string::npos);
	EXPECT_NE(text.find(R"("controllers":[{"al_mac":"02:00:00:00:00:01","name":"a\"b"}])"), std::string::npos);
}

TEST(Status, MarksThisDeviceAndWhetherItRuns) {
	StatusInput input;
	input.al_mac = MacAddr{{2, 0, 0, 0, 0, 1}};
	NodeStatus own, other;
	own.al_mac = input.al_mac;
	other.al_mac = MacAddr{{2, 0, 0, 0, 0, 2}};
	other.note = "x";
	input.nodes = {own, other};
	input.uplink_target = UplinkTarget{other.al_mac, 40};
	const auto text = status_json(input);
	EXPECT_NE(text.find(R"("al_mac":"02:00:00:00:00:01","name":"","local":true)"), std::string::npos);
	EXPECT_NE(text.find(R"("al_mac":"02:00:00:00:00:02","name":"","local":false)"), std::string::npos);
	EXPECT_NE(text.find(R"("note":"x")"), std::string::npos);
	EXPECT_NE(text.find(R"("target":{"bssid":"02:00:00:00:00:02","channel":40})"), std::string::npos);
	EXPECT_TRUE(text.starts_with(R"({"ok":true,"running":true,)"));
	input.running = false;
	EXPECT_TRUE(status_json(input).starts_with(R"({"ok":true,"running":false,)"));
}

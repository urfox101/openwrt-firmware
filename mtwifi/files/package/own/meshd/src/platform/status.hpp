#pragma once
// The answer to `meshd ctl status`.

#include <optional>
#include <string>
#include <vector>

#include "mesh/engine.hpp"
#include "mesh/transport.hpp"
#include "platform/config.hpp"

namespace mesh::platform {

// Whether the Wi-Fi driver was started with what the mesh functions need.
enum class DriverState : std::uint8_t { unknown, off, restart_needed, ready };
[[nodiscard]] DriverState driver_state(std::string_view now, std::string_view at_boot);
// The value of MapMode in a driver profile, empty unless it is there exactly once.
[[nodiscard]] std::string map_mode_of(std::string_view profile);

// This device itself, described like the others.
[[nodiscard]] NodeStatus describe_self(const MacAddr& al_mac, std::string name, const RadioControl& radio);

struct StatusInput {
	bool running{true};
	std::string version;
	Config config;
	bool controller{false};  // the role in force
	MacAddr al_mac;
	DriverState driver{DriverState::unknown};
	bool repeater{false};
	std::vector<Port> ports;
	std::vector<BssConfig> networks;  // handed out by this controller
	std::vector<std::string> problems;
	std::optional<NodeStatus> self;
	std::optional<AgentStatus> agent;
	std::vector<NodeStatus> nodes;
	std::vector<SteeringRecord> steering_log;
	UplinkState uplink{UplinkState::off};
	std::optional<UplinkTarget> uplink_target;
	bool uplink_associated{false}, uplink_four_address{false}, uplink_bridged{false};
};

// Never contains a key.
[[nodiscard]] std::string status_json(const StatusInput& input);

}  // namespace mesh::platform

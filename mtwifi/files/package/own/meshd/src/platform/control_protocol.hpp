#pragma once
// Requests on the control socket: one line of JSON, answered by one line.

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "mesh/engine.hpp"

namespace mesh::platform {

inline constexpr std::size_t kMaxRequest{4096};

struct SteeringPatch {
	std::optional<bool> enabled, dry_run, bands;
	std::optional<int> weak_dbm, better_by_db;
	std::optional<std::chrono::seconds> weak_for, quiet_time;

	[[nodiscard]] SteeringSettings applied_to(SteeringSettings settings) const;
};

struct Request {
	enum class Command : std::uint8_t { status, approve, remove, steering, join, forget_controller, restore };
	Command command{Command::status};
	MacAddr mac;  // approve, remove, join
	SteeringPatch steering;
};

// Ranges also used for the configuration file.
[[nodiscard]] bool steering_in_range(const SteeringSettings& settings);

// A MAC address that can belong to a device.
[[nodiscard]] std::optional<MacAddr> parse_device_mac(std::string_view text);

[[nodiscard]] std::optional<Request> parse_request(std::string_view line);

// The words after `meshd ctl` as a request line, nullopt when they make no sense.
[[nodiscard]] std::optional<std::string> request_from_arguments(std::span<const std::string_view> arguments);

[[nodiscard]] std::string ok_reply();
[[nodiscard]] std::string error_reply(std::string_view message);
// Whether a reply line reports success.
[[nodiscard]] bool reply_ok(std::string_view reply);

}  // namespace mesh::platform

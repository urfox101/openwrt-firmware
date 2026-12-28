#pragma once
// /etc/config/meshd, and what the daemon takes from /etc/config/wireless.

#include <optional>
#include <string>
#include <vector>

#include "mesh/engine.hpp"
#include "platform/uci_text.hpp"
#include "platform/uplink_setup.hpp"

namespace mesh::platform {

enum class Role : std::uint8_t { automatic, controller, agent };

inline constexpr std::size_t kMaxApproved{32};
inline constexpr std::size_t kMaxNetworks{8};

struct Config {
	bool enabled{false};
	Role role{Role::automatic};
	std::vector<MacAddr> approved;      // controller: units that get the Wi-Fi settings
	std::optional<MacAddr> controller;  // agent: the one it is bound to
	std::optional<MacAddr> al_mac;      // default: derived from the bridge
	bool wpa3{true};
	// Agent: use the wireless uplink. Controller: offer a network for it.
	bool uplink{false};
	Band uplink_band{Band::ghz5};
	bool uplink_on_demand{true};  // agent: only while no cable leads to the controller
	SteeringSettings steering;
	std::vector<BssConfig> networks;  // empty: the same as this device

	bool operator==(const Config&) const;
	// Without a remembered choice an "auto" unit is an agent, which changes nothing
	// until some controller approves it. Approving units makes it a controller.
	[[nodiscard]] bool acts_as_controller() const { return role == Role::controller || (role == Role::automatic && !controller && !approved.empty()); }
};

struct ConfigResult {
	Config config;
	std::vector<std::string> problems;  // zh-TW, for the log
};
[[nodiscard]] ConfigResult read_config(const UciPackage& package);

// Lines for `uci batch` that turn what `before` was read from into `after`;
// empty when nothing changed. Only what the daemon itself decides is written:
// enabled, approved, controller and steering.
[[nodiscard]] std::string save_commands(const Config& before, const Config& after);
[[nodiscard]] bool same_saved_state(const Config& a, const Config& b);

// Stable, locally administered, different from the addresses the driver
// derives for its networks by changing the first octet only.
[[nodiscard]] MacAddr derive_al_mac(const MacAddr& bridge);

struct LocalNetwork {
	std::string device;  // the wifi-device section
	Band band{Band::ghz2};
	BssConfig bss;
};
struct LocalNetworks {
	std::vector<LocalNetwork> networks;
	std::vector<std::string> problems;  // zh-TW, without keys
};
// The enabled access points of this device in the network "lan" that are neither
// for guests nor created by meshd: the first of a radio is the one the driver module
// takes as its main network.
[[nodiscard]] LocalNetworks read_local_networks(const UciPackage& wireless);
// The set handed to every agent: no name twice, with the network for wireless
// uplinks when they are allowed. Empty when there is nothing for phones and computers.
[[nodiscard]] std::vector<BssConfig> networks_to_share(const Config& config, const LocalNetworks& local, const std::optional<BssConfig>& backhaul);

[[nodiscard]] std::optional<Security> security_from_uci(std::string_view encryption);

// The older repeater mode owns the uplink interfaces while it is switched on.
[[nodiscard]] bool repeater_active(const UciPackage& wireless);

// Whether meshd ever set up an uplink here, in use or not.
[[nodiscard]] bool has_uplink_section(const UciPackage& wireless);
// The access point meshd_uplink is bound to, on the channel of its radio.
[[nodiscard]] std::optional<UplinkTarget> configured_target(const UciPackage& wireless, Band band);
// The uplink that was in use before a restart. `target` is the text of the file
// with its access point; without that there is no uplink.
[[nodiscard]] std::optional<SavedUplink> read_saved_uplink(const UciPackage& wireless, std::string_view target);

}  // namespace mesh::platform

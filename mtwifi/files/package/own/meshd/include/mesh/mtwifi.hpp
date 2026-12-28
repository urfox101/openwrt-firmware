#pragma once
// Access to the MediaTek mt_wifi driver. Only factories and what the event loop
// needs; the rest is behind RadioControl and UplinkControl.

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "mesh/radio.hpp"
#include "mesh/uplink.hpp"

namespace mesh {

// The profiles of the driver, one per band. Their names depend on the chip: MT7981 or MT7986.
// Those of the MT7981 when there are none, so that the caller reports them as missing.
[[nodiscard]] std::vector<std::string> find_wifi_profiles(const std::string& directory = "/etc/wireless/mediatek");

// Written by portvland: the bridge ports that belong to a VLAN instead of the home
// network, one per line. Nothing of the mesh may happen there.
inline constexpr const char* kSeparatePorts{"/var/run/portvland.separate"};
[[nodiscard]] inline bool separate_port(std::string_view list, std::string_view port) {
	while (!list.empty()) {
		const auto end = list.find('\n');
		if (list.substr(0, end) == port) return true;
		if (end == std::string_view::npos) break;
		list.remove_prefix(end + 1);
	}
	return false;
}

struct WifiDriverOptions {
	std::string bridge{"br-lan"};
	// Those of them that are in the bridge count as cable connections.
	std::vector<std::string> cable_ports{"lan1", "lan2", "lan3", "lan4", "eth1"};
	std::string wireless_config{"/etc/config/wireless"};
	// Copy of the settings from before meshd changed them, mode 0600.
	std::string previous_config{"/etc/meshd/previous-wireless"};
	// Private place for unfinished uci changes, so that nobody else's are committed.
	std::string uci_changes{"/var/run/meshd-uci"};
	// Driver profiles; every one has to contain MapMode=3.
	std::vector<std::string> profiles{find_wifi_profiles()};
	// Holds the MapMode that was in the profiles when the driver was loaded, written
	// once per boot before Wi-Fi starts. The driver has no way to ask for it.
	std::string boot_map_mode{"/var/run/meshd.mapmode"};
};

class WifiDriver {
public:
	virtual ~WifiDriver() = default;  // takes the uplink out of the bridge
	WifiDriver() = default;
	WifiDriver(const WifiDriver&) = delete;
	WifiDriver& operator=(const WifiDriver&) = delete;

	[[nodiscard]] virtual RadioControl& radio() = 0;
	[[nodiscard]] virtual UplinkControl& uplink() = 0;

	// One descriptor for everything: driver events and child processes. It never
	// changes. Poll it for reading and call dispatch() when it is readable.
	[[nodiscard]] virtual int descriptor() const = 0;
	virtual void dispatch(Time now) = 0;
	virtual void tick(Time now) = 0;  // at least once per second, better every 200 ms

	// The driver runs without the Multi-AP mode, or that is not known: no 4-address
	// links, roles or byte counters. Needs `meshd-prepare enable` and a restart.
	[[nodiscard]] virtual bool needs_restart() const = 0;
	// Settings are being written or Wi-Fi is restarting because of them.
	[[nodiscard]] virtual bool busy() const = 0;
	// Puts names, encryption and keys back as they were before the first change and
	// removes everything meshd added. False when there is nothing to restore.
	virtual bool restore_previous() = 0;
};

// Children are awaited by their process id, so the caller must not use waitpid(-1)
// and must not ignore SIGCHLD. Null when the netlink socket cannot be opened.
[[nodiscard]] std::unique_ptr<WifiDriver> make_wifi_driver(WifiDriverOptions options = {});

// Whether the driver of one unit can give both addresses to its additional networks,
// one now and one after the number of its networks has changed. It takes the address
// of the unit, sets the "local" bit and puts the number of the network into the upper
// half of the fourth octet. The uplink follows its access point to such an address
// (section meshd_uplink) when the driver finds it with our password there.
[[nodiscard]] inline bool same_unit(MacAddr a, MacAddr b) {
	a.octets[3] &= 0x0F;
	b.octets[3] &= 0x0F;
	return (a.octets[0] & 0x02) != 0 && a == b;
}

}  // namespace mesh

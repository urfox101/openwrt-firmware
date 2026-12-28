#include "device_state.hpp"

#include <fcntl.h>
#include <sys/file.h>

#include "mesh/mtwifi.hpp"
#include "mesh/platform.hpp"
#include "platform/backhaul.hpp"
#include "platform/json.hpp"
#include "platform/system.hpp"

namespace mesh::app {
namespace {

using namespace mesh::platform;

constexpr const char* kBootMapMode{"/var/run/meshd.mapmode"};

bool daemon_running() {
	const UniqueFd lock{::open(kLockFile, O_RDONLY | O_CLOEXEC)};
	return lock && ::flock(lock.get(), LOCK_SH | LOCK_NB) != 0;
}

std::string status_from_files() {
	StatusInput input;
	input.running = false;
	input.version = kVersion;
	input.driver = read_driver_state();
	const auto package = read_uci_file(kConfigFile);
	if (package) {
		auto result = read_config(*package);
		input.config = std::move(result.config);
		input.problems = std::move(result.problems);
	} else {
		input.problems.emplace_back("無法讀取 /etc/config/meshd");
	}
	input.controller = input.config.acts_as_controller();
	const auto bridge = interface_mac(kBridge);
	if (input.config.al_mac) {
		input.al_mac = *input.config.al_mac;
	} else if (!bridge.is_zero()) {
		input.al_mac = derive_al_mac(bridge);
	}
	if (const auto wireless = read_uci_file(kWirelessFile)) {
		input.repeater = repeater_active(*wireless);
		if (input.controller) {
			const auto local = read_local_networks(*wireless);
			input.networks = networks_to_share(input.config, local, parse_backhaul(read_file(kBackhaulFile, 256).value_or(std::string{})));
			if (input.config.uplink) {
				if (auto place = find_backhaul_place(*wireless, input.config.uplink_band); !place.problem.empty())
					input.problems.push_back(std::move(place.problem));
			}
			input.problems.insert(input.problems.end(), local.problems.begin(), local.problems.end());
		}
	}
	return status_json(input);
}

}  // namespace

DriverState read_driver_state() {
	std::string now;
	for (const auto& path : find_wifi_profiles()) {
		const auto text = read_file(path);
		const std::string mode{text ? map_mode_of(*text) : std::string{}};
		if (mode.empty() || (!now.empty() && mode != now)) return DriverState::unknown;
		now = mode;
	}
	return driver_state(now, read_line(kBootMapMode));
}

std::string reply_without_daemon(bool status) {
	const bool running{daemon_running()};
	if (status && !running) return status_from_files();
	JsonWriter json;
	json.begin_object().field("ok", false).field("running", running);
	json.field("error", running ? "meshd 沒有回應，可能正在啟動" : "meshd 沒有執行").end_object();
	return json.take();
}

}  // namespace mesh::app

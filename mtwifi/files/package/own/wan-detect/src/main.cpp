#include <cstdio>

#include "config.hpp"
#include "daemon.hpp"
#include "json.hpp"
#include "prober.hpp"
#include "runtime.hpp"

namespace {

using namespace wandetect;

int usage() {
	std::fputs(
	    "usage: wan-detect probe\n"
	    "       wan-detect assign <port> [--reload]\n"
	    "       wan-detect status\n"
	    "       wan-detect watch\n",
	    stderr);
	return 2;
}

int probe(const Config& config) {
	const auto network = config.read("network").value_or(UciPackage{});
	// In access point mode the LAN is the network of the main router, whose answers are the right ones.
	const auto results = probe_jacks(!separate_wan_jack(network).empty());
	std::puts(probe_json(results, choose(results, wan_jack(network))).c_str());
	return 0;
}

int assign(Config config, std::string_view jack, bool reload) {
	const auto outcome = config.assign(jack);
	if (!outcome.error.empty()) {
		std::fprintf(stderr, "wan-detect: %s\n", outcome.error.c_str());
		std::printf("{\"changed\":%s,\"error\":%s}\n", outcome.changed ? "true" : "false", json_quote(outcome.error).c_str());
		return 1;
	}
	if (!outcome.has_wan) std::fputs("wan-detect: there is no network.wan, only the bridge ports and the LED are set\n", stderr);
	std::printf("{\"changed\":%s%s}\n", outcome.changed ? "true" : "false", outcome.has_wan ? "" : ",\"note\":\"no network.wan\"");
	if (reload && outcome.changed && !reload_network()) {
		std::fputs("wan-detect: reloading the network failed\n", stderr);
		return 1;
	}
	return 0;
}

}  // namespace

int main(int argc, char** argv) {
	std::vector<std::string_view> arguments(argv + 1, argv + argc);
	std::string directory{"/etc/config"};
	if (arguments.size() >= 2 && arguments[0] == "--config-dir") {  // for tests
		directory = arguments[1];
		arguments.erase(arguments.begin(), arguments.begin() + 2);
	}
	if (arguments.empty()) return usage();
	const Config config{directory};
	const std::string_view command{arguments[0]};
	if (command == "assign") {
		const bool reload{arguments.size() == 3 && arguments[2] == "--reload"};
		if (arguments.size() != 2 && !reload) return usage();
		return assign(config, arguments[1], reload);
	}
	if (arguments.size() != 1) return usage();
	if (command == "probe") return probe(config);
	if (command == "status") return std::puts(status_json().c_str()) < 0 ? 1 : 0;
	if (command == "watch") return run_watcher(config);
	return usage();
}

#include "daemon.hpp"

#include <poll.h>
#include <sys/signalfd.h>

#include <algorithm>
#include <csignal>
#include <cstdio>

#include "json.hpp"
#include "links.hpp"
#include "prober.hpp"
#include "process.hpp"
#include "runtime.hpp"

namespace wandetect {
namespace {

// Events come in groups, and netifd needs a moment to act on them.
constexpr int kGatherMilliseconds{1500};

class Router final : public Outside {
public:
	explicit Router(Config config) : config_{std::move(config)} {}

	[[nodiscard]] bool enabled() const {
		const auto mode = config_.read("routermode");
		const UciSection* const main{mode ? find_section(*mode, "main") : nullptr};
		return main != nullptr && main->get("mode") == "router" && main->get("auto_wan") != "0";
	}

	Situation look() override {
		Situation situation;
		situation.jacks = read_jacks();
		situation.enabled = enabled();
		if (!situation.enabled) return situation;
		if (const auto network = config_.read("network")) {
			// A jack that is still in the LAN bridge as well is not set up as WAN yet.
			situation.wan = separate_wan_jack(*network);
			if (const auto* const wan = find_section(*network, "wan")) situation.proto = wan->get("proto");
		}
		const auto answer = run_process({"ubus", "call", "network.interface.wan", "status"});
		if (!answer.ok()) return situation;
		if (const auto fields = json_scalars(answer.output)) {
			const auto is = [&](const char* name, const char* value) {
				const auto found = fields->find(name);
				return found != fields->end() && found->second == value;
			};
			situation.known = fields->contains("up");
			situation.up = is("up", "true");
			situation.autostart = !is("autostart", "false");
		}
		return situation;
	}

	std::vector<PortResult> probe() override { return probe_jacks(true); }

	bool assign(const std::string& jack) override {
		const auto outcome = config_.assign(jack);
		if (!outcome.error.empty()) {
			std::fprintf(stderr, "cannot move the WAN to %s: %s\n", jack.c_str(), outcome.error.c_str());
			if (!outcome.changed) return false;
		}
		std::fprintf(stderr, "the internet answers at %s, the WAN moves there\n", jack.c_str());
		if (outcome.changed && !reload_network()) std::fputs("reloading the network failed\n", stderr);
		return true;
	}

	void remember(const Memory& memory, bool lasting) override {
		write_links(memory);
		if (lasting) write_worked(memory.worked);
	}

	Seconds now(Seconds /*fallback*/) override { return uptime(); }

private:
	Config config_;
};

}  // namespace

int run_watcher(Config config) {
	Router router{std::move(config)};
	if (!router.enabled()) return 0;
	const UniqueFd lock{lock_watcher()};
	if (!lock) {
		std::fputs("already running\n", stderr);
		return 1;
	}

	sigset_t signals;
	sigemptyset(&signals);
	sigaddset(&signals, SIGTERM);
	sigaddset(&signals, SIGINT);
	::sigprocmask(SIG_BLOCK, &signals, nullptr);
	const UniqueFd stop{::signalfd(-1, &signals, SFD_CLOEXEC | SFD_NONBLOCK)};
	const UniqueFd events{open_link_monitor()};
	if (!stop || !events) {
		std::perror("wan-detect");
		return 1;
	}

	Watcher watcher{router, read_memory(), uptime()};
	Status shown{watcher.status()};
	write_status(shown);
	for (;;) {
		const auto wait = watcher.step(uptime());
		if (watcher.status() != shown) {
			shown = watcher.status();
			write_status(shown);
		}

		const auto until = wait ? std::optional{uptime() + std::max(*wait, Seconds{1})} : std::nullopt;
		for (bool again{true}; again;) {
			std::array<pollfd, 2> ready{{{stop.get(), POLLIN, 0}, {events.get(), POLLIN, 0}}};
			const auto left = until ? std::max(*until - uptime(), Seconds{0}) : Seconds{0};
			const int count{::poll(ready.data(), ready.size(), until ? static_cast<int>(left.count()) * 1000 : -1)};
			if (ready[0].revents != 0) return 0;
			if (count == 0) break;
			if (ready[1].revents == 0 || !drain_link_monitor(events.get())) continue;
			if (::poll(ready.data(), 1, kGatherMilliseconds) > 0) return 0;
			(void)drain_link_monitor(events.get());
			again = false;
		}
	}
}

}  // namespace wandetect

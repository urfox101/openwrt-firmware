#pragma once
// After the way to the LAN has changed: tells the switches where this device is
// now, and asks for a new address when the present one does not fit.

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "mesh/types.hpp"

namespace mesh::platform {

struct LanAddress {
	std::string address, gateway;  // empty when there is none
};

// The gateway of the default route through an interface, from the text of /proc/net/route.
[[nodiscard]] std::string default_gateway(std::string_view routes, std::string_view interface);

class LanRefresh {
public:
	struct System {
		std::function<LanAddress()> lan;
		std::function<bool(const std::vector<std::string>&)> start;  // one program at a time, a new one ends the old one
		std::function<std::optional<int>()> poll;                    // its exit status once it has ended
		std::function<void()> stop{};                                // optional: stops/reaps a timed-out or cancelled program
	};
	explicit LanRefresh(System system) : system_{std::move(system)} {}

	void request(Time now);
	void cancel() {
		step_ = Step::idle;
		if (system_.stop) system_.stop();
	}
	// `ready`: the port the traffic takes now passes frames.
	void tick(Time now, bool ready);
	[[nodiscard]] bool idle() const { return step_ == Step::idle; }

private:
	enum class Step : std::uint8_t { idle, waiting, announcing, asking, renewing };
	void begin(Step step, Time now, const std::vector<std::string>& program);
	void ask(Time now);
	void renew(Time now);

	System system_;
	Step step_{Step::idle};
	Time since_{};
};

}  // namespace mesh::platform

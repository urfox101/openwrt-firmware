#pragma once
// Carries out what the uplink policy decides. The policy itself is in the engine.

#include <functional>
#include <optional>

#include "mesh/engine.hpp"
#include "mesh/uplink.hpp"

namespace mesh::platform {

class UplinkDriver {
public:
	struct Decision {
		UplinkState state{UplinkState::off};
		bool wants_probe{false};
	};
	using Policy = std::function<Decision(const UplinkInputs&, Time)>;

	UplinkDriver(UplinkControl& control, Policy policy) : control_{control}, policy_{std::move(policy)} {}

	// Call every 200 ms. `cable_plugged`: a wired port came up since the last call.
	UplinkState tick(bool enabled, bool cable_plugged, Time now);
	[[nodiscard]] UplinkState state() const { return state_; }

private:
	UplinkControl& control_;
	Policy policy_;
	UplinkState state_{UplinkState::off};
	std::optional<Time> probe_started_;
	bool probe_stale_{false};
	std::optional<Time> disconnected_since_;
	bool failed_{false};
};

}  // namespace mesh::platform

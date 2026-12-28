#include "platform/uplink_driver.hpp"

namespace mesh::platform {
namespace {
constexpr std::chrono::seconds kProbeTimeout{10};
constexpr std::chrono::seconds kReconnectAfter{40};
}  // namespace

UplinkState UplinkDriver::tick(bool enabled, bool cable_plugged, Time now) {
	UplinkInputs inputs;
	inputs.enabled = enabled;
	inputs.associated = enabled && control_.associated();
	inputs.four_address = inputs.associated && control_.four_address();
	inputs.cable_connected = control_.cable_connected();
	// The policy sees only whether any cable is connected. A second one is just as
	// dangerous, so it counts as a port that is not ready yet.
	inputs.port_settling = cable_plugged || control_.port_settling();
	inputs.loop_detected = control_.loop_detected();

	if (probe_started_) {
		// An answer about the cables of a moment ago must not let the uplink in.
		probe_stale_ = probe_stale_ || inputs.port_settling || !inputs.associated || inputs.loop_detected;
		if (const auto result = control_.probe_result()) {
			if (!probe_stale_) inputs.cable_reaches_uplink = result;
			probe_started_.reset();
		} else if (now - *probe_started_ >= kProbeTimeout) {
			probe_started_.reset();
		}
	}

	const Decision decision{policy_(inputs, now)};
	state_ = decision.state;
	const bool bridge{state_ == UplinkState::active};
	if (bridge != control_.bridged()) {
		const bool done{control_.set_bridged(bridge)};
		if (!done && !failed_) log(LogLevel::error, bridge ? "無法把無線回程加入橋接" : "無法把無線回程移出橋接");
		failed_ = !done;
	}

	if (!enabled || inputs.associated) {
		disconnected_since_.reset();
	} else if (!disconnected_since_) {
		disconnected_since_ = now;
	} else if (now - *disconnected_since_ >= kReconnectAfter) {
		control_.reconnect();
		disconnected_since_ = now;
	}

	if (decision.wants_probe && !probe_started_) {
		(void)control_.probe_result();  // drop an answer that came after the timeout
		control_.start_probe();
		probe_started_ = now;
		probe_stale_ = false;
	}
	return state_;
}

}  // namespace mesh::platform

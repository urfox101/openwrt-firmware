#pragma once
// The wireless uplink of an agent (ApCli interface) and the LAN bridge around
// it. Implemented by src/mtwifi. When it may be bridged is decided by
// UplinkPolicy in engine.hpp, never here.

#include <optional>
#include <string>

#include "mesh/types.hpp"

namespace mesh {

class UplinkControl {
public:
	virtual ~UplinkControl() = default;
	UplinkControl() = default;
	UplinkControl(const UplinkControl&) = delete;
	UplinkControl& operator=(const UplinkControl&) = delete;

	// Join this backhaul network on that band; does nothing when already set up so.
	virtual bool configure(Band band, const BssConfig& backhaul,
	                       const UplinkTarget& target) = 0;  // only this access point on its channel, never any other with the same name
	virtual void disable() = 0;                              // leaves the bridge first
	virtual void reconnect() = 0;                            // the driver tries only once per request

	[[nodiscard]] virtual bool associated() const = 0;
	[[nodiscard]] virtual bool four_address() const = 0;
	[[nodiscard]] virtual bool cable_connected() const = 0;
	[[nodiscard]] virtual bool port_settling() const = 0;
	[[nodiscard]] virtual bool loop_detected() = 0;  // since the last call

	// Asks over the cable for an address that only the uplink owns; an answer means
	// both lead to the same network. The result arrives later, never blocks.
	virtual void start_probe() = 0;
	[[nodiscard]] virtual std::optional<bool> probe_result() = 0;  // once per probe

	virtual bool set_bridged(bool bridged) = 0;
	[[nodiscard]] virtual bool bridged() const = 0;
};

}  // namespace mesh

#pragma once
// The one place that knows which Wi-Fi driver module is used.

#include <memory>

#include "mesh/radio.hpp"
#include "mesh/uplink.hpp"

namespace mesh::app {

class Driver {
public:
	virtual ~Driver() = default;  // takes the uplink out of the bridge
	Driver() = default;
	Driver(const Driver&) = delete;
	Driver& operator=(const Driver&) = delete;

	[[nodiscard]] virtual RadioControl& radio() = 0;
	[[nodiscard]] virtual UplinkControl& uplink() = 0;
	[[nodiscard]] virtual int descriptor() const = 0;  // poll for reading, then dispatch()
	virtual void dispatch(Time now) = 0;
	virtual void tick(Time now) = 0;
	[[nodiscard]] virtual bool needs_restart() const = 0;
	virtual bool restore_previous() = 0;
};

[[nodiscard]] std::unique_ptr<Driver> make_driver();  // null on failure

}  // namespace mesh::app

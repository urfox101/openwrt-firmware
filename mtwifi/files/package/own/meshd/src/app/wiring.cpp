#include "wiring.hpp"

#include "mesh/mtwifi.hpp"

namespace mesh::app {
namespace {

class MtWifi final : public Driver {
public:
	explicit MtWifi(std::unique_ptr<WifiDriver> driver) : driver_{std::move(driver)} {}

	RadioControl& radio() override { return driver_->radio(); }
	UplinkControl& uplink() override { return driver_->uplink(); }
	int descriptor() const override { return driver_->descriptor(); }
	void dispatch(Time now) override { driver_->dispatch(now); }
	void tick(Time now) override { driver_->tick(now); }
	bool needs_restart() const override { return driver_->needs_restart(); }
	bool restore_previous() override { return driver_->restore_previous(); }

private:
	std::unique_ptr<WifiDriver> driver_;
};

}  // namespace

std::unique_ptr<Driver> make_driver() {
	auto driver = make_wifi_driver();
	return driver ? std::make_unique<MtWifi>(std::move(driver)) : nullptr;
}

}  // namespace mesh::app

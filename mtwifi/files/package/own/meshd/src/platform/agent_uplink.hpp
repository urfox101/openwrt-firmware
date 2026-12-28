#pragma once
// The wireless uplink of an agent, from what is known about the controller to
// the bridge. The older repeater mode has priority: both use the same interface.
//
// The uplink ties the radio to the channel of the controller. On demand it is
// therefore set up only without a cable to the controller, and rests otherwise:
// not in the configuration, but remembered.

#include <functional>
#include <map>
#include <optional>
#include <string>

#include "platform/config.hpp"
#include "platform/uplink_driver.hpp"
#include "platform/uplink_setup.hpp"

namespace mesh::platform {

class AgentUplink {
public:
	struct Files {
		std::function<std::optional<UciPackage>()> wireless;
		std::function<void(const std::string&)> save_target;   // empty: there is none
		std::function<void(const std::string&)> save_network;  // on demand only, the same way
	};
	struct OnDemand {
		bool enabled{false};
		std::string_view network;  // the saved text of backhaul_text()
	};
	// `target`: the saved text of target_text().
	AgentUplink(UplinkControl& control, UplinkDriver::Policy policy, Files files, Band band, const UciPackage& wireless, std::string_view target, Time now,
	            OnDemand on_demand);

	void wireless_changed(const UciPackage& wireless, Time now);
	void set_backhaul(std::optional<BssConfig> backhaul);
	void forget();  // the controller, and its access point with it
	// `targets`: what the controller has told last. `reachable`: it was heard lately.
	void tick(const std::map<Band, UplinkTarget>& targets, bool reachable, bool cable_plugged, Time now);

	[[nodiscard]] bool allowed() const { return !repeater_; }
	[[nodiscard]] UplinkState state() const { return resting_ && setup_.wanted() ? UplinkState::standby : driver_.state(); }
	[[nodiscard]] std::optional<UplinkTarget> target() const { return in_use_ ? std::optional{in_use_->target} : std::nullopt; }

private:
	void update(const std::map<Band, UplinkTarget>& targets, Time now);
	void make_room(Time now);
	void choose(bool reachable, Time now);
	void remember();

	UplinkControl& control_;
	UplinkDriver driver_;
	Files files_;
	Band band_;
	UplinkSetup setup_;
	std::optional<SavedUplink> in_use_;
	bool repeater_{false};
	bool on_demand_{false}, resting_{false};
	std::optional<Time> change_since_;  // the cable speaks for the other state
	Time next_check_{}, repeat_at_{};
};

}  // namespace mesh::platform

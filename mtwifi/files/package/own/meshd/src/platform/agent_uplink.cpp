#include "platform/agent_uplink.hpp"

#include <algorithm>

#include "platform/backhaul.hpp"

namespace mesh::platform {
namespace {
constexpr std::chrono::seconds kCheckInterval{1};
constexpr std::chrono::seconds kRetry{30};
constexpr std::chrono::minutes kRepeat{10};
// Each change restarts Wi-Fi, so not for a cable that is only moved.
constexpr std::chrono::seconds kNoCable{5};
constexpr std::chrono::seconds kNoController{120};  // on top of the time until it counts as gone
constexpr std::chrono::seconds kCableProven{60};
// Without the uplink only the cable can have brought the controller's messages, but
// for a while (180 s) "reachable" may still speak of the time before.
constexpr std::chrono::seconds kCableLikely{240};

std::optional<SavedUplink> resting_uplink(Band band, std::string_view target, std::string_view network) {
	auto backhaul = parse_backhaul(network);
	const auto access_point = parse_target(target, band);
	if (!backhaul || !access_point) return std::nullopt;
	return SavedUplink{band, std::move(*backhaul), *access_point};
}
}  // namespace

AgentUplink::AgentUplink(UplinkControl& control, UplinkDriver::Policy policy, Files files, Band band, const UciPackage& wireless, std::string_view target,
                         Time now, OnDemand on_demand)
    : control_{control},
      driver_{control, std::move(policy)},
      files_{std::move(files)},
      band_{band},
      setup_{band, on_demand.enabled && !has_uplink_section(wireless) ? resting_uplink(band, target, on_demand.network) : read_saved_uplink(wireless, target)},
      repeater_{repeater_active(wireless)},
      on_demand_{on_demand.enabled},
      resting_{on_demand.enabled && !has_uplink_section(wireless)} {
	setup_.follow(configured_target(wireless, band_));
	if (repeater_) {
		if (has_uplink_section(wireless)) make_room(now);
		log(LogLevel::warning, "中繼模式使用中，不啟用無線回程");
	} else if (!setup_.wanted() && has_uplink_section(wireless)) {
		control_.disable();  // would join who knows whom
	}
}

void AgentUplink::wireless_changed(const UciPackage& wireless, Time now) {
	setup_.follow(configured_target(wireless, band_));
	if (repeater_active(wireless) == repeater_) return;
	repeater_ = !repeater_;
	next_check_ = {};
	log(LogLevel::info, repeater_ ? "中繼模式已開啟，停用無線回程" : "中繼模式已關閉，無線回程可以使用");
	if (repeater_) make_room(now);
}

// What is known stays, for the time after the repeater mode.
void AgentUplink::make_room(Time now) {
	driver_.tick(false, false, now);
	control_.disable();
	in_use_.reset();
}

void AgentUplink::set_backhaul(std::optional<BssConfig> backhaul) {
	setup_.set_backhaul(std::move(backhaul));
	next_check_ = {};
}

void AgentUplink::forget() {
	setup_ = UplinkSetup{band_, std::nullopt};
	next_check_ = {};
	change_since_.reset();
	if (repeater_ || on_demand_) files_.save_target({});
	if (on_demand_) files_.save_network({});
}

// Rest while the cable leads to the controller, and only then.
void AgentUplink::choose(bool reachable, Time now) {
	const bool cable{control_.cable_connected()};
	std::chrono::seconds wait{};
	bool change{false};
	if (resting_) {
		change = !cable || !reachable;
		wait = cable ? kNoController : kNoCable;
	} else if (cable && in_use_) {
		const bool proven{driver_.state() == UplinkState::standby};
		change = proven || (reachable && !control_.associated());
		wait = proven ? kCableProven : kCableLikely;
	}
	if (!change) {
		change_since_.reset();
		return;
	}
	if (!change_since_) change_since_ = now;
	if (now - *change_since_ < wait) return;
	change_since_.reset();
	resting_ = !resting_;
	next_check_ = {};
	if (setup_.wanted()) log(LogLevel::info, resting_ ? "網路線通到主控，收起無線回程" : "沒有網路線通到主控，啟用無線回程");
}

// After a restart without a cable nobody else could tell.
void AgentUplink::remember() {
	const auto known = setup_.wanted();
	if (!on_demand_ || !known) return;
	files_.save_target(target_text(known->band, known->target));
	files_.save_network(backhaul_text(known->backhaul));
}

void AgentUplink::tick(const std::map<Band, UplinkTarget>& targets, bool reachable, bool cable_plugged, Time now) {
	if (repeater_) return;
	if (on_demand_) choose(reachable, now);
	if (now >= next_check_) update(targets, now);
	driver_.tick(in_use_.has_value(), cable_plugged, now);
}

// Only the controller's own access point: agents that join each other would form a loop.
void AgentUplink::update(const std::map<Band, UplinkTarget>& targets, Time now) {
	next_check_ = now + kCheckInterval;
	setup_.set_targets(targets);
	remember();
	if (resting_) {
		if (in_use_) control_.disable();
		in_use_.reset();
		return;
	}
	// Nobody tells when writing the settings failed later. Repeating changes nothing
	// when they are there.
	if (!in_use_ || control_.associated()) repeat_at_ = now + kRepeat;
	const bool repeat{now >= repeat_at_};
	if (setup_.wanted() == in_use_ && !repeat) return;
	// The driver module may have followed the access point to another channel just now.
	if (const auto wireless = files_.wireless()) setup_.follow(configured_target(*wireless, band_));
	const auto wanted = setup_.wanted();
	if (wanted == in_use_ && !repeat) return;
	repeat_at_ = now + kRepeat;
	if (!wanted) {
		control_.disable();
		in_use_.reset();
		files_.save_target({});
	} else if (control_.configure(wanted->band, wanted->backhaul, wanted->target)) {
		in_use_ = wanted;
		files_.save_target(target_text(wanted->band, wanted->target));
	} else {
		log(LogLevel::warning, "無法設定無線回程，稍後再試");
		next_check_ = now + kRetry;
	}
}

}  // namespace mesh::platform

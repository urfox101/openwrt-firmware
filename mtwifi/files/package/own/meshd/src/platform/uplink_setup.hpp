#pragma once
// Which access point the wireless uplink has to join. The network comes with
// the settings from the controller, the access point from its topology, and both
// are remembered: after a restart the uplink may be the only way to the controller.

#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "mesh/types.hpp"

namespace mesh::platform {

struct SavedUplink {
	Band band{Band::ghz5};
	BssConfig backhaul;
	UplinkTarget target;
	bool operator==(const SavedUplink&) const = default;
};

// An access point on a channel of that band.
[[nodiscard]] bool usable_target(Band band, const UplinkTarget& target);

// One line "5g aa:bb:cc:dd:ee:ff 36". The network and its key are in the
// section meshd_uplink of /etc/config/wireless already.
[[nodiscard]] std::string target_text(Band band, const UplinkTarget& target);
[[nodiscard]] std::optional<UplinkTarget> parse_target(std::string_view text, Band band);  // nullopt also for another band

class UplinkSetup {
public:
	UplinkSetup(Band band, const std::optional<SavedUplink>& saved);

	void set_backhaul(std::optional<BssConfig> backhaul) { backhaul_ = std::move(backhaul); }
	// What the controller has told last, repeated as often as wanted. The known one
	// stays while it has not told, and only a new message replaces it.
	void set_targets(const std::map<Band, UplinkTarget>& targets);
	// What /etc/config/wireless says now. The driver module writes a new channel
	// there when it finds the same access point on another one, so that is newer
	// than a remembered target, but not than one that is still to be written.
	void follow(const std::optional<UplinkTarget>& configured);

	// nullopt: no uplink, as long as network or access point are unknown.
	[[nodiscard]] std::optional<SavedUplink> wanted() const;

private:
	Band band_;
	std::optional<BssConfig> backhaul_;
	std::optional<UplinkTarget> target_, told_;
	bool written_{true};  // target_ has been in the configuration
};

}  // namespace mesh::platform

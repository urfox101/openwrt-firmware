#pragma once
// Reads /etc/config/wireless and works out the uci commands that bring it to a
// wanted state. No file access here.

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "mesh/types.hpp"

namespace mesh::mtwifi {

inline constexpr std::size_t kMaxNetworks{4};  // per radio, each one costs memory in the driver
inline constexpr std::string_view kUplinkSection{"meshd_uplink"};

struct Section {
	std::string type;
	std::string id;  // name, or "@wifi-iface[2]" for a section without one
	std::vector<std::pair<std::string, std::vector<std::string>>> options;

	[[nodiscard]] const std::vector<std::string>* find(std::string_view option) const;
	[[nodiscard]] std::string get(std::string_view option) const;  // empty when missing
	[[nodiscard]] bool enabled() const;
};

class WirelessConfig {
public:
	struct Radio {
		std::string name;
		Band band{Band::ghz2};
		bool enabled{true};
	};
	struct AccessPoint {
		std::string radio;
		Band band{Band::ghz2};
		std::string interface;  // "rax1"; counted over disabled ones too, as the driver does
		std::string section;
		bool main{false};
		BssConfig config;  // with key
	};
	struct Uplink {
		Band band{Band::ghz2};
		UplinkTarget target;  // channel 0 when that of the radio is not fixed
		BssConfig backhaul;   // with key
	};

	// Nullopt when the text is not a complete uci file.
	[[nodiscard]] static std::optional<WirelessConfig> parse(std::string_view text);

	[[nodiscard]] const std::vector<Section>& sections() const { return sections_; }
	[[nodiscard]] const Section* section(std::string_view id) const;
	[[nodiscard]] std::vector<Radio> radios() const;
	// Enabled networks of the LAN, without the guest network.
	[[nodiscard]] std::vector<AccessPoint> access_points() const;
	// The first enabled one that is not ours, or the first one when all are off.
	[[nodiscard]] const Section* main_section(std::string_view radio) const;
	[[nodiscard]] bool repeater_enabled() const;
	// When meshd_uplink is enabled and bound to one access point.
	[[nodiscard]] std::optional<Uplink> uplink() const;

private:
	std::vector<Section> sections_;
};

struct Plan {
	std::string commands;      // for "uci batch", empty when nothing has to change
	bool reload{false};        // Wi-Fi has to restart for it
	bool changes_main{false};  // name, encryption, key or state of a network of the user
	std::string error;         // zh-TW; nothing may be changed then
};

struct UplinkWish {
	Band band{Band::ghz5};
	BssConfig backhaul;
	UplinkTarget target;
};

// Known on that band and without radar detection, for which our own networks would
// have to stay silent for a minute first.
[[nodiscard]] bool usable_uplink_channel(Band band, std::uint8_t channel);

// Radio name to networks; an empty list switches off what meshd added there. The
// first network for phones goes into the main section; without one that is left
// alone, and only sections of our own are added.
[[nodiscard]] Plan plan_networks(const WirelessConfig& config, const std::map<std::string, std::vector<BssConfig>>& networks);
// The uplink shares the channel of the radio, so that is set too. The channel from
// before is noted in the section of the uplink and comes back when it is switched
// off. Another access point or channel alone needs no restart: see Uplink::connect().
[[nodiscard]] Plan plan_uplink(const WirelessConfig& config, const std::optional<UplinkWish>& wish);  // nullopt: off
// Without previous settings the main networks have never been changed.
[[nodiscard]] Plan plan_restore(const WirelessConfig& config, const std::optional<WirelessConfig>& previous);

[[nodiscard]] std::string interface_name(Band band, bool uplink, std::size_t index);
// Value of "MapMode" in a driver profile.
[[nodiscard]] std::optional<std::string> profile_value(std::string_view profile, std::string_view key);

}  // namespace mesh::mtwifi

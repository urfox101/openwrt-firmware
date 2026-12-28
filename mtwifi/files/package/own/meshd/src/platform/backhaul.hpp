#pragma once
// The controller's own hidden network for wireless uplinks. Its name and key do
// not depend on the main network, so agents without a cable stay connected when
// that gets a new password.

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "mesh/radio.hpp"
#include "mesh/wsc.hpp"
#include "platform/uci_text.hpp"

namespace mesh::platform {

[[nodiscard]] BssConfig make_backhaul(const MacAddr& al_mac, const wsc::RandomSource& random);
// Text of the file that keeps it. Contains the key.
[[nodiscard]] std::string backhaul_text(const BssConfig& network);
[[nodiscard]] std::optional<BssConfig> parse_backhaul(std::string_view text);

struct BackhaulPlace {
	std::string device;   // the wifi-device section, empty when it cannot be offered
	std::string problem;  // zh-TW, then not empty
};
// An uplink cannot follow a channel that changes by itself or waits for radar.
[[nodiscard]] BackhaulPlace find_backhaul_place(const UciPackage& wireless, Band band);
// Radios on which the network is switched on.
[[nodiscard]] std::vector<std::string> radios_with_backhaul(const UciPackage& wireless);

// Switches the network on and off. Repeats what did not work, but ever more
// seldom: each attempt may write to the flash and restart Wi-Fi.
class BackhaulOffer {
public:
	explicit BackhaulOffer(RadioControl& radio) : radio_{radio} {}

	// By radio: the network, or nothing to switch it off.
	using Wish = std::map<std::string, std::vector<BssConfig>>;
	void want(Wish wish);
	void finished(bool ok, Time now);  // ApplyFinished
	void tick(Time now);

private:
	void retry(Time now);

	RadioControl& radio_;
	Wish wish_;
	bool pending_{false}, running_{false};
	std::optional<Time> next_try_;
	std::chrono::seconds wait_{0};
};

}  // namespace mesh::platform

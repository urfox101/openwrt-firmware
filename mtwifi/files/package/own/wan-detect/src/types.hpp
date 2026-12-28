#pragma once
// Names and addresses used everywhere in this program.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wandetect {

using Mac = std::array<std::uint8_t, 6>;
using Ipv4 = std::uint32_t;  // host byte order, 0 means none

// The four sockets of the Nokia EA0326GMP. eth1 is the one labelled WAN.
inline constexpr std::array<std::string_view, 4> kJacks{"lan1", "lan2", "lan3", "eth1"};
inline constexpr std::string_view kLabelledWan{"eth1"};
inline constexpr std::string_view kLanBridge{"br-lan"};

[[nodiscard]] constexpr bool is_jack(std::string_view name) {
	for (const auto jack : kJacks) {
		if (jack == name) return true;
	}
	return false;
}

struct Network {
	Ipv4 address{0};
	Ipv4 mask{0};
};

// Whether two networks share addresses. A missing mask counts as /24.
[[nodiscard]] constexpr bool overlap(Network a, Network b) {
	constexpr Ipv4 usual{0xFFFFFF00U};
	const Ipv4 mask{(a.mask != 0 ? a.mask : usual) & (b.mask != 0 ? b.mask : usual)};
	return (a.address & mask) == (b.address & mask);
}

}  // namespace wandetect

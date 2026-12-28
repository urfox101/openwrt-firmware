#pragma once
// The two questions this program sends and the answers it understands. Everything
// that is parsed here comes from an unknown cable, so nothing in it is trusted.

#include <span>
#include <variant>

#include "types.hpp"

namespace wandetect {

// Tells the questions of the jacks apart: lan1, lan2 and lan3 share one MAC address.
struct Question {
	Mac mac{};
	std::uint32_t id{0};
};

inline constexpr std::size_t kMaxAcName{64};

[[nodiscard]] std::vector<std::uint8_t> build_discover(const Question& question);
[[nodiscard]] std::vector<std::uint8_t> build_padi(const Question& question);

struct DhcpOffer {
	Mac from{};
	std::uint32_t id{0};
	Mac client{};
	Ipv4 source{0};  // of the packet
	Ipv4 server{0};
	Ipv4 address{0};
	Ipv4 mask{0};
	Ipv4 gateway{0};
};

struct PppoeOffer {
	Mac from{};
	Mac to{};
	std::uint32_t id{0};
	std::string ac;  // printable, at most kMaxAcName characters
};

// A DISCOVER or PADI. With an id of ours it came out of one jack and in at another.
struct SeenQuestion {
	std::uint32_t id{0};
	Mac client{};
};

using Frame = std::variant<std::monostate, DhcpOffer, PppoeOffer, SeenQuestion>;

// A whole Ethernet frame without VLAN tag. monostate for anything else or anything malformed.
[[nodiscard]] Frame parse_frame(std::span<const std::uint8_t> frame);

// Text from the wire that ends up in JSON and in a web page: ASCII without markup characters.
[[nodiscard]] std::string printable(std::string_view raw, std::size_t limit = kMaxAcName);

}  // namespace wandetect

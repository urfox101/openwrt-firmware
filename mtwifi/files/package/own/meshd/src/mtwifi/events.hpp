#pragma once
// Turns the bytes of a routing netlink socket into events. The driver wraps its
// own events in "wireless extensions" attributes of RTM_NEWLINK messages.

#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "mesh/types.hpp"

namespace mesh::mtwifi {

struct LinkEvent {
	std::uint32_t ifindex{0};
	std::string name;
	bool up{false};
	bool gone{false};
};

struct StationReport {
	enum class Kind : std::uint8_t { answer, joined, left, uplink };
	Kind kind{Kind::answer};
	std::uint32_t ifindex{0};
	StationInfo info;  // with 32-bit counters; only mac and is_backhaul when left
	bool connected{false};
	std::uint16_t reason{0};
};

struct StationListEnd {};
struct UtilizationReport {
	std::uint32_t ifindex{0};
	std::uint8_t value{0};
};
struct BeaconFragment {
	MacAddr station;
	bool last{false};
	Bytes data;
};
struct BeaconEnd {
	MacAddr station;
};
struct ChannelReport {
	std::uint32_t ifindex{0};
	std::uint8_t channel{0};
};
struct UplinkReport {
	std::uint32_t ifindex{0};
	bool connected{false};
};
struct BtmAnswer {
	std::uint32_t ifindex{0};
	MacAddr station;
	std::uint8_t status{0};
	std::optional<MacAddr> target;
};
struct Overrun {};  // the kernel dropped messages

using DriverEvent =
    std::variant<LinkEvent, StationReport, StationListEnd, UtilizationReport, BeaconFragment, BeaconEnd, ChannelReport, UplinkReport, BtmAnswer, Overrun>;

// Never fails: whatever is damaged or unknown is left out.
[[nodiscard]] std::vector<DriverEvent> parse_netlink(ByteView datagram);

}  // namespace mesh::mtwifi

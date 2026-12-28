#pragma once
// Decisions about bridge ports and the frames on them.

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "mesh/transport.hpp"

namespace mesh::platform {

inline constexpr std::size_t kMaxPorts{32};
inline constexpr std::size_t kEthernetHeader{14};
inline constexpr std::size_t kMaxPayload{1500};

// One member of the bridge as the kernel describes it.
struct InterfaceFacts {
	std::string name;
	int index{0};
	MacAddr mac;
	bool up{false};  // with carrier
	bool wireless{false};
	int speed_mbps{0};  // 0: unknown
	bool operator==(const InterfaceFacts&) const = default;
};

// What only the Wi-Fi driver knows about a port.
struct WirelessDetails {
	MacAddr bssid;
	bool station{false};
	std::uint8_t channel{0};
	Band band{Band::ghz2};
	bool ht{false}, vht{false}, he{false};
};

[[nodiscard]] std::uint16_t wired_media_type(int speed_mbps);
[[nodiscard]] std::uint16_t wireless_media_type(const WirelessDetails& details);
// Interface names of the mt_wifi driver, for kernels that do not mark them as wireless.
[[nodiscard]] bool wireless_name(std::string_view name);
[[nodiscard]] bool station_name(std::string_view name);

// The bridge members that are up, in a stable order.
[[nodiscard]] std::vector<Port> make_ports(const std::vector<InterfaceFacts>& members, const std::map<std::string, WirelessDetails>& details);

// An interface that was created again under the same name needs a new socket.
struct SocketChanges {
	std::vector<std::string> close;
	std::vector<InterfaceFacts> open;
};
[[nodiscard]] SocketChanges plan_sockets(const std::map<std::string, int>& open, const std::vector<InterfaceFacts>& members);

// Whether a wired port is up now that was not before. Then the wireless uplink must be checked again.
[[nodiscard]] bool new_cable(const std::vector<InterfaceFacts>& before, const std::vector<InterfaceFacts>& now);

// Takes an Ethernet frame apart. nullopt unless it is a 1905 or LLDP frame from
// somebody else for one of the multicast addresses or for us.
[[nodiscard]] std::optional<Frame> decode_frame(const std::string& port, ByteView data, const std::set<MacAddr>& own);
// Empty when the frame must not be sent.
[[nodiscard]] Bytes encode_frame(const MacAddr& destination, const MacAddr& source, std::uint16_t ether_type, ByteView payload);

}  // namespace mesh::platform

#pragma once
// Pieces of 1905 messages that agent and controller have in common, and channel facts.

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "mesh/al.hpp"
#include "mesh/transport.hpp"
#include "mesh/types.hpp"

namespace mesh {

inline constexpr std::uint8_t kRoleAccessPoint{0x00};
inline constexpr std::uint8_t kRoleStation{0x40};

[[nodiscard]] bool is_wireless_media(std::uint16_t media_type);
// The 10 octets that describe an 802.11 interface.
[[nodiscard]] Bytes wireless_info(const MacAddr& bssid, std::uint8_t role, std::uint8_t channel);
[[nodiscard]] std::optional<std::uint8_t> wireless_role(const tlv::LocalInterface& interface);

// One TLV per local port with neighbours behind it.
void add_neighbors(Cmdu& cmdu, const AbstractionLayer& al, const std::vector<Port>& ports);

// Device identification of IEEE 1905.1 (0x15), so that people can tell controllers apart.
[[nodiscard]] Tlv identification(const std::string& name, const std::string& manufacturer, const std::string& model);
[[nodiscard]] std::string identified_name(const Cmdu& cmdu);  // empty when absent

// The approved units, from the controller to them inside the policy request. 1905
// has nothing for this, so it is a vendor TLV (0x0B); others skip it. The OUI is
// a locally administered one, which belongs to nobody.
inline constexpr std::size_t kMaxMembers{64};
[[nodiscard]] Tlv member_list(const std::set<MacAddr>& members);
[[nodiscard]] std::optional<std::set<MacAddr>> find_members(const Cmdu& cmdu);

[[nodiscard]] Band band_of(std::uint8_t channel);
[[nodiscard]] bool needs_radar_check(std::uint8_t channel);
// The 20 MHz channels that may be the primary one. For 80 and 160 MHz classes
// `channel` is the centre. Empty when the combination does not exist.
[[nodiscard]] std::vector<std::uint8_t> primary_channels(std::uint8_t op_class, std::uint8_t channel);
[[nodiscard]] bool offers_channel(const RadioInfo& radio, std::uint8_t channel);

}  // namespace mesh

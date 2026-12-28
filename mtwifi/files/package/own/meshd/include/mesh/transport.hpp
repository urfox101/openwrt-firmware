#pragma once
// The network ports 1905 runs on, as seen by the protocol code.

#include <string>
#include <vector>

#include "mesh/bytes.hpp"
#include "mesh/types.hpp"

namespace mesh {

inline constexpr std::uint16_t kEtherType1905{0x893A};
inline constexpr std::uint16_t kEtherTypeLldp{0x88CC};
inline constexpr MacAddr kMulticast1905{{0x01, 0x80, 0xC2, 0x00, 0x00, 0x13}};
inline constexpr MacAddr kMulticastLldp{{0x01, 0x80, 0xC2, 0x00, 0x00, 0x0E}};

struct Port {
	std::string name;  // "lan1", "rax0", "apclix0"
	MacAddr mac;
	std::uint16_t media_type{0xFFFF};  // 1905 media type
	bool wireless{false};
	MacAddr bssid;            // wireless only
	bool station{false};      // wireless only: true for the uplink side
	std::uint8_t channel{0};  // wireless only
	bool operator==(const Port&) const = default;
};

struct Frame {
	std::string port;  // where it came in
	MacAddr destination;
	MacAddr source;
	std::uint16_t ether_type{0};
	Bytes payload;  // may carry Ethernet padding
};

class Transport {
public:
	virtual ~Transport() = default;
	Transport() = default;
	Transport(const Transport&) = delete;
	Transport& operator=(const Transport&) = delete;

	// Only ports of the LAN bridge that are up. Never the WAN or the guest network.
	[[nodiscard]] virtual std::vector<Port> ports() const = 0;
	// Multicast goes out of this one port only, unicast wherever the bridge sends it when port is empty.
	virtual bool send(const std::string& port, const MacAddr& destination, std::uint16_t ether_type, ByteView payload) = 0;
};

}  // namespace mesh

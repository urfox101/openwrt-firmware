// The LLDP frame that shows whether a bridge sits between two 1905 devices.

#include "mesh/al.hpp"

namespace mesh {
namespace {

constexpr unsigned kEnd{0};
constexpr unsigned kChassisId{1};
constexpr unsigned kPortId{2};
constexpr unsigned kTimeToLive{3};
constexpr std::uint8_t kChassisIsMac{4};
constexpr std::uint8_t kPortIsMac{3};
constexpr std::uint16_t kLifetimeSeconds{180};

// 7 bits of type, 9 bits of length.
constexpr std::uint16_t header(unsigned type, unsigned length) { return static_cast<std::uint16_t>(type << 9U | length); }

std::optional<MacAddr> read_mac(ByteView value, std::uint8_t subtype) {
	Reader in{value};
	const auto found = in.u8();
	const auto mac = in.mac();
	if (!in.done() || found != subtype) return std::nullopt;
	return mac;
}

}  // namespace

Bytes encode_lldp(const MacAddr& al_mac, const MacAddr& port_mac) {
	Writer out;
	out.u16(header(kChassisId, 7)).u8(kChassisIsMac).mac(al_mac);
	out.u16(header(kPortId, 7)).u8(kPortIsMac).mac(port_mac);
	out.u16(header(kTimeToLive, 2)).u16(kLifetimeSeconds);
	return out.u16(header(kEnd, 0)).take();
}

std::optional<LldpInfo> decode_lldp(ByteView payload) {
	Reader in{payload};
	std::optional<MacAddr> chassis;
	std::optional<MacAddr> port;
	bool alive{false};
	while (true) {
		const unsigned head = in.u16();
		const auto value = in.bytes(head & 0x1FFU);
		if (!in.ok()) return std::nullopt;
		const unsigned type = head >> 9U;
		if (type == kEnd) break;
		if (type == kChassisId) chassis = read_mac(value, kChassisIsMac);
		if (type == kPortId) port = read_mac(value, kPortIsMac);
		if (type == kTimeToLive) alive = Reader{value}.u16() != 0;
	}
	if (!chassis || !port || !alive) return std::nullopt;
	return LldpInfo{*chassis, *port};
}

}  // namespace mesh

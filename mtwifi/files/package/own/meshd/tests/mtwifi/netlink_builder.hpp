#pragma once
// Builds the netlink messages that the driver's events arrive in, byte by byte
// and without using the structures of the module.

#include <string>

#include "mesh/types.hpp"

namespace mesh::test {

inline const MacAddr kPhone{{0x02, 0x11, 0x22, 0x33, 0x44, 0x55}};

inline void le16(Bytes& out, unsigned value) {
	out.push_back(static_cast<std::uint8_t>(value));
	out.push_back(static_cast<std::uint8_t>(value >> 8U));
}
inline void le32(Bytes& out, std::uint32_t value) {
	le16(out, value & 0xFFFFU);
	le16(out, value >> 16U);
}
inline void put32(Bytes& data, std::size_t offset, std::uint32_t value) {
	for (unsigned i{0}; i < 4; ++i) data.at(offset + i) = static_cast<std::uint8_t>(value >> (8U * i));
}
inline void put16(Bytes& data, std::size_t offset, unsigned value) {
	data.at(offset) = static_cast<std::uint8_t>(value);
	data.at(offset + 1) = static_cast<std::uint8_t>(value >> 8U);
}
inline void append(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }

inline Bytes attribute(unsigned type, const Bytes& content) {
	Bytes out;
	le16(out, static_cast<unsigned>(content.size() + 4));
	le16(out, type);
	append(out, content);
	while (out.size() % 4 != 0) out.push_back(0);
	return out;
}

inline Bytes link_message(std::uint32_t ifindex, std::uint32_t flags, const Bytes& attributes, unsigned type = 16) {
	Bytes out;
	le32(out, static_cast<std::uint32_t>(32 + attributes.size()));
	le16(out, type);
	le16(out, 0);
	le32(out, 0);
	le32(out, 0);
	le16(out, 0);
	le16(out, 1);
	le32(out, ifindex);
	le32(out, flags);
	le32(out, 0);
	append(out, attributes);
	return out;
}

inline Bytes name_attribute(const std::string& name) {
	Bytes text(name.begin(), name.end());
	text.push_back(0);
	return attribute(3, text);
}

inline Bytes custom_event(unsigned oid, const Bytes& data) {
	Bytes event;
	le16(event, static_cast<unsigned>(16 + data.size()));
	le16(event, 0x8C02);
	le32(event, 0);
	le16(event, static_cast<unsigned>(data.size()));
	le16(event, oid);
	le32(event, 0);
	append(event, data);
	return link_message(4, 1, attribute(11, event));
}

// Garbage in everything that is not given, as the driver leaves it.
inline Bytes wapp_event(std::uint8_t id, std::uint32_t ifindex, const Bytes& body) {
	Bytes out(248, 0xEE);
	out[0] = 246;
	out[1] = id;
	put32(out, 2, ifindex);
	std::copy(body.begin(), body.end(), out.begin() + 6);
	return custom_event(0x0647, out);
}

struct Client {
	MacAddr mac{kPhone};
	std::uint8_t state{2};
	unsigned seconds{60};
	std::uint32_t tx{1000}, rx{2000};
	bool four_address{false};
	bool measures{false};
};
inline Bytes client_info(const Client& client) {
	Bytes out(95, 0);
	std::copy(client.mac.octets.begin(), client.mac.octets.end(), out.begin());
	std::fill_n(out.begin() + 6, 6, std::uint8_t{0xEE});  // the driver's BSSID is not to be trusted
	out[12] = client.state;
	put16(out, 13, client.seconds);
	put16(out, 15, 866);
	put16(out, 17, 433);
	out[19] = static_cast<std::uint8_t>(-61);
	put32(out, 20, client.tx);
	put32(out, 24, client.rx);
	put32(out, 28, 10);
	put32(out, 32, 20);
	out[63] = 0x80;
	out[64] = client.measures ? 1 : 0;
	put16(out, 82, 8);
	out[85] = client.four_address ? 1 : 0;
	return out;
}

}  // namespace mesh::test

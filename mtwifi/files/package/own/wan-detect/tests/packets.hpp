#pragma once
// Answers as servers send them, with fields to break.

#include "frames.hpp"

namespace wandetect::test {

using Bytes = std::vector<std::uint8_t>;

inline constexpr Mac kOurs{0xC8, 0x9C, 0xBB, 0xB2, 0x3C, 0xDD};
inline constexpr Mac kServer{0x02, 0, 0, 0, 0, 1};
inline constexpr Question kAsked{kOurs, 0x11223344};

constexpr Ipv4 ip(unsigned a, unsigned b, unsigned c, unsigned d) { return a << 24U | b << 16U | c << 8U | d; }

inline void put16(Bytes& out, std::size_t at, unsigned value) {
	out[at] = static_cast<std::uint8_t>(value >> 8U);
	out[at + 1] = static_cast<std::uint8_t>(value & 0xFFU);
}
inline void put32(Bytes& out, std::size_t at, std::uint32_t value) {
	put16(out, at, value >> 16U);
	put16(out, at + 2, value & 0xFFFFU);
}

inline void fix_ip_checksum(Bytes& frame) {
	put16(frame, 24, 0);
	std::uint32_t sum{0};
	for (std::size_t i{14}; i < 34; i += 2) sum += static_cast<std::uint32_t>(frame[i]) << 8U | frame[i + 1];
	while (sum > 0xFFFFU) sum = (sum & 0xFFFFU) + (sum >> 16U);
	put16(frame, 24, ~sum & 0xFFFFU);
}

struct OfferText {
	Ipv4 server{ip(100, 64, 0, 1)};
	Ipv4 address{ip(100, 64, 0, 9)};
	Ipv4 mask{ip(255, 255, 255, 0)};
	Ipv4 gateway{ip(100, 64, 0, 1)};
	Mac from{kServer};
	Question to{kAsked};
	unsigned type{2};
};

inline Bytes option(unsigned code, Ipv4 value) {
	Bytes out{static_cast<std::uint8_t>(code), 4, 0, 0, 0, 0};
	put32(out, 2, value);
	return out;
}

// A BOOTREPLY with these options, whatever they are.
inline Bytes reply_with(const Bytes& options, const OfferText& text = {}) {
	Bytes frame(14 + 20 + 8 + 236 + 4);
	std::fill_n(frame.begin(), 6, std::uint8_t{0xFF});
	std::copy(text.from.begin(), text.from.end(), frame.begin() + 6);
	put16(frame, 12, 0x0800);
	frame.insert(frame.end(), options.begin(), options.end());
	frame[14] = 0x45;
	put16(frame, 16, static_cast<unsigned>(frame.size() - 14));
	frame[22] = 64;
	frame[23] = 17;
	put32(frame, 26, text.server);
	put32(frame, 30, 0xFFFFFFFFU);
	fix_ip_checksum(frame);
	put16(frame, 34, 67);
	put16(frame, 36, 68);
	put16(frame, 38, static_cast<unsigned>(frame.size() - 34));
	frame[42] = 2;
	frame[43] = 1;
	frame[44] = 6;
	put32(frame, 46, text.to.id);
	put32(frame, 58, text.address);
	std::copy(text.to.mac.begin(), text.to.mac.end(), frame.begin() + 70);
	put32(frame, 278, 0x63825363);
	return frame;
}

inline Bytes offer(const OfferText& text = {}) {
	Bytes options{53, 1, static_cast<std::uint8_t>(text.type)};
	const auto add = [&](unsigned code, Ipv4 value) {
		if (value == 0) return;
		const Bytes one{option(code, value)};
		options.insert(options.end(), one.begin(), one.end());
	};
	add(54, text.server);
	add(1, text.mask);
	add(3, text.gateway);
	options.push_back(255);
	return reply_with(options, text);
}

inline Bytes tag(unsigned type, std::string_view value) {
	Bytes out(4);
	put16(out, 0, type);
	put16(out, 2, static_cast<unsigned>(value.size()));
	out.insert(out.end(), value.begin(), value.end());
	return out;
}

inline Bytes pppoe(unsigned code, const Bytes& tags, const Question& to = kAsked, const Mac& from = kServer) {
	Bytes frame(20);
	std::copy(to.mac.begin(), to.mac.end(), frame.begin());
	std::copy(from.begin(), from.end(), frame.begin() + 6);
	put16(frame, 12, 0x8863);
	frame[14] = 0x11;
	frame[15] = static_cast<std::uint8_t>(code);
	put16(frame, 18, static_cast<unsigned>(tags.size()));
	frame.insert(frame.end(), tags.begin(), tags.end());
	return frame;
}

inline Bytes host_uniq(std::uint32_t id) {
	Bytes out{0x01, 0x03, 0, 4, 0, 0, 0, 0};
	put32(out, 4, id);
	return out;
}

inline Bytes pado(std::string_view ac, const Question& to = kAsked, const Mac& from = kServer) {
	Bytes tags{tag(0x0102, ac)};
	const Bytes id{host_uniq(to.id)};
	tags.insert(tags.end(), id.begin(), id.end());
	return pppoe(0x07, tags, to, from);
}

}  // namespace wandetect::test

#include "frames.hpp"

#include <algorithm>
#include <optional>

namespace wandetect {
namespace {

using Octets = std::span<const std::uint8_t>;

constexpr Mac kBroadcast{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr unsigned kEthernetHeader{14};
constexpr unsigned kIpHeader{20};
constexpr unsigned kUdpHeader{8};
constexpr unsigned kBootpHeader{236};
constexpr unsigned kEtherIpv4{0x0800};
constexpr unsigned kEtherPppoeDiscovery{0x8863};
constexpr unsigned kServerPort{67};
constexpr unsigned kClientPort{68};
constexpr std::uint32_t kDhcpCookie{0x63825363};
constexpr unsigned kPadi{0x09};
constexpr unsigned kPado{0x07};
constexpr unsigned kTagEnd{0x0000};
constexpr unsigned kTagServiceName{0x0101};
constexpr unsigned kTagAcName{0x0102};
constexpr unsigned kTagHostUniq{0x0103};

void put16(std::vector<std::uint8_t>& out, unsigned value) {
	out.push_back(static_cast<std::uint8_t>(value >> 8U));
	out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t value) {
	put16(out, value >> 16U);
	put16(out, value & 0xFFFFU);
}

void put(std::vector<std::uint8_t>& out, Octets data) { out.insert(out.end(), data.begin(), data.end()); }

// The callers have checked the length.
unsigned get16(Octets data, std::size_t at) { return static_cast<unsigned>(data[at]) << 8U | data[at + 1]; }
std::uint32_t get32(Octets data, std::size_t at) { return static_cast<std::uint32_t>(get16(data, at)) << 16U | get16(data, at + 2); }

Mac get_mac(Octets data, std::size_t at) {
	Mac mac{};
	std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(at), mac.size(), mac.begin());
	return mac;
}

unsigned checksum(Octets data) {
	std::uint32_t sum{0};
	for (std::size_t i{0}; i < data.size(); ++i) sum += i % 2 == 0 ? static_cast<std::uint32_t>(data[i]) << 8U : data[i];
	while (sum > 0xFFFFU) sum = (sum & 0xFFFFU) + (sum >> 16U);
	return ~sum & 0xFFFFU;
}

// One address a device could really have.
bool host_address(Ipv4 address) {
	const unsigned first{address >> 24U};
	return first != 0 && first != 127 && first < 224;
}

bool valid_mask(Ipv4 mask) { return mask != 0 && (~mask & (~mask + 1U)) == 0; }

struct Options {
	unsigned type{0};
	Ipv4 server{0};
	Ipv4 mask{0};
	Ipv4 gateway{0};
};

std::optional<Options> parse_options(Octets data) {
	Options result;
	std::size_t at{0};
	while (at < data.size()) {
		const unsigned code{data[at++]};
		if (code == 0) continue;
		if (code == 255) return result;
		if (at >= data.size()) return std::nullopt;
		const std::size_t length{data[at++]};
		if (length > data.size() - at) return std::nullopt;
		const Octets value{data.subspan(at, length)};
		at += length;
		if (code == 53 && length == 1) result.type = value[0];
		if (code == 54 && length == 4) result.server = get32(value, 0);
		if (code == 1 && length == 4 && valid_mask(get32(value, 0))) result.mask = get32(value, 0);
		if (code == 3 && length >= 4 && length % 4 == 0 && host_address(get32(value, 0))) result.gateway = get32(value, 0);
	}
	// Servers must write the end mark, some do not.
	return result;
}

Frame parse_dhcp(Octets frame) {
	const Octets ip{frame.subspan(kEthernetHeader)};
	if (ip.size() < kIpHeader || ip[0] >> 4U != 4) return {};
	const std::size_t header{(ip[0] & 0x0FU) * 4U};
	const std::size_t total{get16(ip, 2)};
	if (header < kIpHeader || total < header + kUdpHeader || total > ip.size()) return {};
	if ((get16(ip, 6) & 0x3FFFU) != 0 || ip[9] != 17 || checksum(ip.first(header)) != 0) return {};

	const Octets udp{ip.subspan(header, total - header)};
	const std::size_t length{get16(udp, 4)};
	if (length < kUdpHeader + kBootpHeader + 4 || length > udp.size()) return {};
	const unsigned to{get16(udp, 2)};
	const Octets bootp{udp.subspan(kUdpHeader, length - kUdpHeader)};
	if (bootp[1] != 1 || bootp[2] != 6 || get32(bootp, kBootpHeader) != kDhcpCookie) return {};
	const auto options = parse_options(bootp.subspan(kBootpHeader + 4));
	if (!options) return {};

	const std::uint32_t id{get32(bootp, 4)};
	const Mac client{get_mac(bootp, 28)};
	if (to == kServerPort && bootp[0] == 1 && options->type == 1) return SeenQuestion{id, client};
	if (to != kClientPort || get16(udp, 0) != kServerPort || bootp[0] != 2 || options->type != 2) return {};

	DhcpOffer offer;
	offer.from = get_mac(frame, 6);
	offer.id = id;
	offer.client = client;
	offer.source = get32(ip, 12);
	offer.server = options->server != 0 ? options->server : offer.source;
	offer.address = get32(bootp, 16);
	offer.mask = options->mask;
	offer.gateway = options->gateway;
	if (!host_address(offer.address) || !host_address(offer.server)) return {};
	return offer;
}

Frame parse_pppoe(Octets frame) {
	const Octets pppoe{frame.subspan(kEthernetHeader)};
	if (pppoe.size() < 6 || pppoe[0] != 0x11 || get16(pppoe, 2) != 0) return {};
	const unsigned code{pppoe[1]};
	const std::size_t length{get16(pppoe, 4)};
	if ((code != kPado && code != kPadi) || length > pppoe.size() - 6) return {};

	const Octets tags{pppoe.subspan(6, length)};
	std::optional<std::uint32_t> id;
	std::string ac;
	std::size_t at{0};
	while (at < tags.size()) {
		if (tags.size() - at < 4) return {};
		const unsigned type{get16(tags, at)};
		const std::size_t size{get16(tags, at + 2)};
		at += 4;
		if (size > tags.size() - at) return {};
		const Octets value{tags.subspan(at, size)};
		at += size;
		if (type == kTagEnd) break;
		if (type == kTagHostUniq && size == 4) id = get32(value, 0);
		if (type == kTagAcName) ac = printable({reinterpret_cast<const char*>(value.data()), value.size()});
	}
	if (!id) return {};
	const Mac from{get_mac(frame, 6)};
	if (code == kPadi) return SeenQuestion{*id, from};
	return PppoeOffer{from, get_mac(frame, 0), *id, std::move(ac)};
}

}  // namespace

std::vector<std::uint8_t> build_discover(const Question& question) {
	std::vector<std::uint8_t> bootp{1, 1, 6, 0};
	put32(bootp, question.id);
	put32(bootp, 0x8000);  // seconds 0, answer as broadcast
	bootp.resize(28);      // no addresses
	put(bootp, question.mac);
	bootp.resize(kBootpHeader);
	put32(bootp, kDhcpCookie);
	// DISCOVER; asks for mask, router and name servers.
	put(bootp, std::array<std::uint8_t, 9>{53, 1, 1, 55, 3, 1, 3, 6, 255});
	bootp.resize(300);  // the least some servers accept

	std::vector<std::uint8_t> udp;
	put16(udp, kClientPort);
	put16(udp, kServerPort);
	put16(udp, kUdpHeader + static_cast<unsigned>(bootp.size()));
	put16(udp, 0);
	put(udp, bootp);
	std::vector<std::uint8_t> pseudo;
	put32(pseudo, 0);
	put32(pseudo, 0xFFFFFFFFU);
	put16(pseudo, 17);
	put16(pseudo, static_cast<unsigned>(udp.size()));
	put(pseudo, udp);
	const unsigned sum{checksum(pseudo)};
	udp[6] = static_cast<std::uint8_t>((sum != 0 ? sum : 0xFFFFU) >> 8U);
	udp[7] = static_cast<std::uint8_t>((sum != 0 ? sum : 0xFFFFU) & 0xFFU);

	std::vector<std::uint8_t> ip{0x45, 0x10};
	put16(ip, kIpHeader + static_cast<unsigned>(udp.size()));
	put32(ip, 0);
	put16(ip, 64U << 8U | 17U);
	put16(ip, 0);
	put32(ip, 0);
	put32(ip, 0xFFFFFFFFU);
	const unsigned ip_sum{checksum(ip)};
	ip[10] = static_cast<std::uint8_t>(ip_sum >> 8U);
	ip[11] = static_cast<std::uint8_t>(ip_sum & 0xFFU);

	std::vector<std::uint8_t> frame;
	put(frame, kBroadcast);
	put(frame, question.mac);
	put16(frame, kEtherIpv4);
	put(frame, ip);
	put(frame, udp);
	return frame;
}

std::vector<std::uint8_t> build_padi(const Question& question) {
	std::vector<std::uint8_t> frame;
	put(frame, kBroadcast);
	put(frame, question.mac);
	put16(frame, kEtherPppoeDiscovery);
	put16(frame, 0x1100U | kPadi);
	put16(frame, 0);
	put16(frame, 12);
	put16(frame, kTagServiceName);  // empty: any service
	put16(frame, 0);
	put16(frame, kTagHostUniq);
	put16(frame, 4);
	put32(frame, question.id);
	frame.resize(60);
	return frame;
}

Frame parse_frame(std::span<const std::uint8_t> frame) {
	if (frame.size() < kEthernetHeader) return {};
	switch (get16(frame, 12)) {
		case kEtherIpv4:
			return parse_dhcp(frame);
		case kEtherPppoeDiscovery:
			return parse_pppoe(frame);
		default:
			return {};
	}
}

std::string printable(std::string_view raw, std::size_t limit) {
	constexpr std::string_view markup{"<>&\"'`\\"};
	std::string out;
	for (const char c : raw.substr(0, limit)) out.push_back(c < 0x20 || c > 0x7E || markup.find(c) != std::string_view::npos ? '?' : c);
	return out;
}

}  // namespace wandetect

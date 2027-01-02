#include "mbim.hpp"

#include <algorithm>

namespace mobilenet {
namespace {

using Uuid = std::array<std::uint8_t, 16>;
constexpr Uuid kBasicConnect{0xa2, 0x89, 0xcc, 0x33, 0xbc, 0xbb, 0x8b, 0x4f, 0xb6, 0xb0, 0x13, 0x3e, 0xc2, 0xaa, 0xe6, 0xdf};
constexpr Uuid kInternet{0x7e, 0x5e, 0x2a, 0x7e, 0x4e, 0x6f, 0x72, 0x72, 0x73, 0x6b, 0x65, 0x6e, 0x7e, 0x5e, 0x2a, 0x7e};
constexpr std::size_t kLongest{65536};

void put32(Bytes& out, std::uint32_t value) {
	for (unsigned shift{0}; shift < 32; shift += 8) out.push_back(static_cast<std::uint8_t>(value >> shift));
}

Bytes finish(Bytes message) {
	const auto size = static_cast<std::uint32_t>(message.size());
	for (std::size_t i{0}; i < 4; ++i) message[4 + i] = static_cast<std::uint8_t>(size >> (8 * i));
	return message;
}

Bytes header(std::uint32_t type, std::uint32_t transaction) {
	Bytes out;
	put32(out, type);
	put32(out, 0);
	put32(out, transaction);
	return out;
}

// A fixed part, and after it the texts that it points to.
class Body {
public:
	explicit Body(std::size_t fixed) : fixed_{fixed} {}
	void number(std::uint32_t value) { put32(head_, value); }
	void text(std::string_view value) {
		// UTF-16. Names of access points, names and PINs are plain ASCII.
		put32(head_, value.empty() ? 0 : static_cast<std::uint32_t>(fixed_ + tail_.size()));
		put32(head_, static_cast<std::uint32_t>(value.size() * 2));
		for (const char c : value) {
			tail_.push_back(static_cast<std::uint8_t>(c));
			tail_.push_back(0);
		}
		while (tail_.size() % 4 != 0) tail_.push_back(0);
	}
	void raw(const Uuid& id) { head_.insert(head_.end(), id.begin(), id.end()); }
	[[nodiscard]] Bytes get() const {
		Bytes all{head_};
		all.insert(all.end(), tail_.begin(), tail_.end());
		return all;
	}

private:
	std::size_t fixed_;
	Bytes head_;
	Bytes tail_;
};

std::string address_at(std::span<const std::uint8_t> body, std::size_t at) {
	if (at == 0 || at + 4 > body.size()) return {};
	std::string text;
	for (std::size_t i{0}; i < 4; ++i) text += (i != 0 ? "." : "") + std::to_string(body[at + i]);
	return text == "0.0.0.0" ? std::string{} : text;
}

}  // namespace

std::uint32_t get32(std::span<const std::uint8_t> data, std::size_t at) {
	if (data.size() < 4 || at > data.size() - 4) return 0;
	return data[at] | std::uint32_t{data[at + 1]} << 8U | std::uint32_t{data[at + 2]} << 16U | std::uint32_t{data[at + 3]} << 24U;
}

Bytes open_message(std::uint32_t transaction, std::uint32_t longest) {
	auto out = header(1, transaction);
	put32(out, longest);
	return finish(std::move(out));
}

Bytes close_message(std::uint32_t transaction) { return finish(header(2, transaction)); }

Bytes command_message(std::uint32_t transaction, Cid cid, bool set, const Bytes& body) {
	auto out = header(3, transaction);
	put32(out, 1);  // one part
	put32(out, 0);
	out.insert(out.end(), kBasicConnect.begin(), kBasicConnect.end());
	put32(out, static_cast<std::uint32_t>(cid));
	put32(out, set ? 1 : 0);
	put32(out, static_cast<std::uint32_t>(body.size()));
	out.insert(out.end(), body.begin(), body.end());
	return finish(std::move(out));
}

std::optional<Message> Assembler::add(std::span<const std::uint8_t> packet) {
	if (packet.size() < 12 || get32(packet, 4) < 12 || get32(packet, 4) > packet.size()) return std::nullopt;
	packet = packet.first(get32(packet, 4));
	const auto type = get32(packet, 0);
	Message message;
	message.transaction = get32(packet, 8);
	if (type == 0x80000001U || type == 0x80000002U || type == 0x80000004U) {
		message.kind = type == 0x80000001U ? Message::Kind::opened : type == 0x80000002U ? Message::Kind::closed : Message::Kind::error;
		message.status = get32(packet, 12);
		return message;
	}
	if ((type != 0x80000003U && type != 0x80000007U) || packet.size() < 20) return std::nullopt;
	const auto current = get32(packet, 16);
	if (current == 0) {
		total_ = get32(packet, 12);
		next_ = 0;
		parts_.clear();
	}
	if (current != next_ || current >= total_ || parts_.size() + packet.size() > kLongest) {
		total_ = 0;
		return std::nullopt;
	}
	parts_.insert(parts_.end(), packet.begin() + 20, packet.end());
	if (++next_ < total_) return std::nullopt;

	// service, command, for answers the status, length, data
	const bool answer{type == 0x80000003U};
	const std::size_t start{answer ? 28U : 24U};
	const std::span<const std::uint8_t> all{parts_};
	if (all.size() < start || get32(all, start - 4) > all.size() - start) return std::nullopt;
	message.kind = answer ? Message::Kind::done : Message::Kind::indication;
	message.basic = std::ranges::equal(all.first(16), kBasicConnect);
	message.cid = static_cast<Cid>(get32(all, 16));
	message.status = answer ? get32(all, 20) : 0;
	const auto body = all.subspan(start, get32(all, start - 4));
	message.body.assign(body.begin(), body.end());
	return message;
}

Bytes radio_on() {
	Body body{4};
	body.number(1);
	return body.get();
}

Bytes enter_pin(std::string_view pin) {
	Body body{24};
	body.number(2);  // PIN1
	body.number(0);  // enter
	body.text(pin);
	body.text({});
	return body.get();
}

Bytes attach() {
	Body body{4};
	body.number(0);
	return body.get();
}

Bytes connect_body(bool on, const Access& access) {
	Body body{60};
	body.number(0);  // the first and only session
	body.number(on ? 1 : 0);
	body.text(on ? access.apn : "");
	body.text(on ? access.user : "");
	body.text(on ? access.password : "");
	body.number(0);  // no compression
	body.number(!on ? 0 : access.auth == "pap" ? 1 : access.auth == "chap" ? 2 : 0);
	body.number(1);  // IPv4
	body.raw(kInternet);
	return body.get();
}

Bytes ip_query() { return Bytes(60, 0); }

std::string text_at(std::span<const std::uint8_t> body, std::size_t at) {
	const std::size_t start{get32(body, at)};
	const std::size_t size{get32(body, at + 4)};
	if (start > body.size() || size > body.size() - start) return {};
	std::string out;
	for (std::size_t i{start}; i + 1 < start + size; i += 2) {
		const unsigned c{body[i] | static_cast<unsigned>(body[i + 1]) << 8U};
		if (c < 32 || (c >= 0xD800 && c < 0xE000)) continue;
		if (c < 0x80) {
			out += static_cast<char>(c);
		} else if (c < 0x800) {
			out += static_cast<char>(0xC0U | c >> 6U);
			out += static_cast<char>(0x80U | (c & 0x3FU));
		} else {
			out += static_cast<char>(0xE0U | c >> 12U);
			out += static_cast<char>(0x80U | (c >> 6U & 0x3FU));
			out += static_cast<char>(0x80U | (c & 0x3FU));
		}
	}
	return out;
}

IpSettings parse_ip(std::span<const std::uint8_t> body) {
	IpSettings ip;
	const auto available = get32(body, 4);
	if ((available & 1U) != 0 && get32(body, 12) > 0) {
		const std::size_t at{get32(body, 16)};
		ip.prefix = get32(body, at);
		ip.address = address_at(body, at == 0 ? 0 : at + 4);
		if (ip.prefix == 0 || ip.prefix > 32) ip.prefix = 32;
	}
	if ((available & 2U) != 0) ip.gateway = address_at(body, get32(body, 28));
	if ((available & 4U) != 0) {
		for (std::size_t i{0}; i < std::min<std::size_t>(get32(body, 36), 4); ++i) {
			if (auto dns = address_at(body, get32(body, 40) + 4 * i); !dns.empty()) ip.dns.push_back(std::move(dns));
		}
	}
	if (const auto mtu = get32(body, 52); (available & 8U) != 0 && mtu >= 576 && mtu <= 9000) ip.mtu = mtu;
	return ip;
}

}  // namespace mobilenet

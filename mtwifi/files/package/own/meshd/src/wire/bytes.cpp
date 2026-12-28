#include "mesh/bytes.hpp"

#include <charconv>
#include <cstdio>

namespace mesh {

std::string MacAddr::str() const {
	std::array<char, 18> text{};
	std::snprintf(text.data(), text.size(), "%02x:%02x:%02x:%02x:%02x:%02x", octets[0], octets[1], octets[2], octets[3], octets[4], octets[5]);
	return text.data();
}

std::optional<MacAddr> MacAddr::parse(std::string_view text) {
	if (text.size() != 17) return std::nullopt;
	MacAddr mac;
	for (std::size_t i = 0; i < 6; ++i) {
		const char* const at = text.data() + i * 3;
		if (i < 5 && at[2] != ':') return std::nullopt;
		const auto [end, error] = std::from_chars(at, at + 2, mac.octets[i], 16);
		if (error != std::errc{} || end != at + 2) return std::nullopt;
	}
	return mac;
}

ByteView Reader::bytes(std::size_t count) {
	if (count > data_.size()) {
		ok_ = false;
		data_ = {};
		return {};
	}
	const auto taken = data_.first(count);
	data_ = data_.subspan(count);
	return taken;
}

ByteView Reader::rest() { return bytes(data_.size()); }

std::uint8_t Reader::u8() {
	const auto b = bytes(1);
	return b.empty() ? std::uint8_t{0} : b[0];
}

std::uint16_t Reader::u16() {
	const auto b = bytes(2);
	return b.empty() ? std::uint16_t{0} : static_cast<std::uint16_t>(b[0] << 8U | b[1]);
}

std::uint32_t Reader::u32() {
	const std::uint32_t high = u16();
	return high << 16U | u16();
}

MacAddr Reader::mac() {
	MacAddr mac;
	const auto b = bytes(6);
	std::copy(b.begin(), b.end(), mac.octets.begin());
	return mac;
}

Writer& Writer::u8(std::uint8_t value) {
	data_.push_back(value);
	return *this;
}

Writer& Writer::u16(std::uint16_t value) { return u8(static_cast<std::uint8_t>(value >> 8U)).u8(static_cast<std::uint8_t>(value & 0xffU)); }

Writer& Writer::u32(std::uint32_t value) { return u16(static_cast<std::uint16_t>(value >> 16U)).u16(static_cast<std::uint16_t>(value & 0xffffU)); }

Writer& Writer::mac(const MacAddr& value) { return bytes(value.octets); }

Writer& Writer::bytes(ByteView value) {
	data_.insert(data_.end(), value.begin(), value.end());
	return *this;
}

Writer& Writer::text(std::string_view value) {
	data_.insert(data_.end(), value.begin(), value.end());
	return *this;
}

}  // namespace mesh

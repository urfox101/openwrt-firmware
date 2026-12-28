#pragma once
// Byte buffers, MAC addresses and bounds-checked big-endian access.

#include <array>
#include <compare>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mesh {

using Bytes = std::vector<std::uint8_t>;
using ByteView = std::span<const std::uint8_t>;

struct MacAddr {
	std::array<std::uint8_t, 6> octets{};

	auto operator<=>(const MacAddr&) const = default;
	[[nodiscard]] bool is_zero() const { return *this == MacAddr{}; }
	[[nodiscard]] bool is_multicast() const { return (octets[0] & 1U) != 0; }
	[[nodiscard]] std::string str() const;  // "aa:bb:cc:dd:ee:ff"
	[[nodiscard]] static std::optional<MacAddr> parse(std::string_view text);
};

// Reads from untrusted input. After the first read past the end every further
// read yields zeros and ok() stays false, so a decoder checks once at the end.
class Reader {
public:
	explicit Reader(ByteView data) : data_{data} {}

	std::uint8_t u8();
	std::uint16_t u16();
	std::uint32_t u32();
	MacAddr mac();
	ByteView bytes(std::size_t count);  // empty when too short
	ByteView rest();

	[[nodiscard]] std::size_t remaining() const { return data_.size(); }
	[[nodiscard]] bool ok() const { return ok_; }
	[[nodiscard]] bool done() const { return ok_ && data_.empty(); }  // all consumed, no error

private:
	ByteView data_;
	bool ok_{true};
};

class Writer {
public:
	Writer& u8(std::uint8_t value);
	Writer& u16(std::uint16_t value);
	Writer& u32(std::uint32_t value);
	Writer& mac(const MacAddr& value);
	Writer& bytes(ByteView value);
	Writer& text(std::string_view value);

	[[nodiscard]] std::size_t size() const { return data_.size(); }
	[[nodiscard]] const Bytes& data() const { return data_; }
	[[nodiscard]] Bytes take() { return std::move(data_); }

private:
	Bytes data_;
};

}  // namespace mesh

template <>
struct std::hash<mesh::MacAddr> {
	std::size_t operator()(const mesh::MacAddr& mac) const noexcept {
		std::uint64_t value{0};
		for (const auto octet : mac.octets) value = value << 8U | octet;
		return std::hash<std::uint64_t>{}(value);
	}
};

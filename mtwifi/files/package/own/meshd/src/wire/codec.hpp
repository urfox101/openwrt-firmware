#pragma once
// Helpers shared by the TLV encoders and decoders.

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

#include "mesh/bytes.hpp"

namespace mesh::codec {

inline constexpr std::size_t kMaxTlvValue{0xFFFF};
inline constexpr std::size_t kMaxCount{0xFF};
inline constexpr std::size_t kMaxSsid{32};

inline constexpr std::uint8_t bit(bool set, std::uint8_t mask) { return set ? mask : std::uint8_t{0}; }

inline std::uint8_t to_octet(std::int8_t value) { return static_cast<std::uint8_t>(value); }
inline std::int8_t to_signed(std::uint8_t value) { return static_cast<std::int8_t>(value); }

template <class T>
std::optional<T> finish(const Reader& reader, T& value) {
	if (!reader.done()) return std::nullopt;
	return std::move(value);
}

// Count (u8) and items. Stops at 255 items or before the value would outgrow a
// TLV, so the count always matches what follows. `reserve` octets come after it.
template <class Items, class Put>
void put_list(Writer& out, const Items& items, Put put, std::size_t reserve = 0) {
	Writer body;
	std::size_t count{0};
	for (const auto& item : items) {
		if (count == kMaxCount) break;
		Writer one;
		put(one, item);
		if (out.size() + 1 + body.size() + one.size() + reserve > kMaxTlvValue) break;
		body.bytes(one.data());
		++count;
	}
	out.u8(static_cast<std::uint8_t>(count)).bytes(body.data());
}

// Items up to the end of the value, without a count.
template <class Items, class Put>
void put_rest(Writer& out, const Items& items, std::size_t item_size, Put put) {
	const std::size_t room = (kMaxTlvValue - out.size()) / item_size;
	std::size_t count{0};
	for (const auto& item : items) {
		if (count++ == room) break;
		put(out, item);
	}
}

inline void put_short_bytes(Writer& out, ByteView data, std::size_t limit = kMaxCount) {
	const auto kept = data.first(std::min(data.size(), limit));
	out.u8(static_cast<std::uint8_t>(kept.size())).bytes(kept);
}

inline void put_ssid(Writer& out, const std::string& ssid) {
	const auto kept = std::string_view{ssid}.substr(0, kMaxSsid);
	out.u8(static_cast<std::uint8_t>(kept.size())).text(kept);
}

inline void put_macs(Writer& out, const std::vector<MacAddr>& macs) {
	put_list(out, macs, [](Writer& w, const MacAddr& mac) { w.mac(mac); });
}

// The loops end at the first short read, so a forged count costs nothing.
template <class Get>
void get_items(Reader& in, std::size_t count, Get get) {
	for (std::size_t i = 0; i < count && in.ok(); ++i) get();
}

template <class Get>
void get_list(Reader& in, Get get) {
	get_items(in, in.u8(), get);
}

inline Bytes to_bytes(ByteView view) { return {view.begin(), view.end()}; }
inline Bytes get_short_bytes(Reader& in) { return to_bytes(in.bytes(in.u8())); }

inline std::vector<MacAddr> get_macs(Reader& in) {
	std::vector<MacAddr> macs;
	get_list(in, [&] { macs.push_back(in.mac()); });
	return macs;
}

// False when longer than an SSID can be.
inline bool get_ssid(Reader& in, std::string& ssid) {
	const std::size_t length = in.u8();
	if (length > kMaxSsid) return false;
	const auto text = in.bytes(length);
	ssid.assign(text.begin(), text.end());
	return true;
}

}  // namespace mesh::codec

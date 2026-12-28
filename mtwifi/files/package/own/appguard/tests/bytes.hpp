#pragma once
#include "hello.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

using Data = std::vector<std::uint8_t>;

inline void number(Data &d, std::size_t v, int bytes) {
	for (int i = bytes - 1; i >= 0; --i)
		d.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
inline void append(Data &d, const Data &x) { d.insert(d.end(), x.begin(), x.end()); }

// front: bytes of another extension before the name, like the big keys browsers send now.
inline Data hello(std::string_view name, std::size_t front = 0) {
	Data ext;
	if (front) {
		number(ext, 51, 2);
		number(ext, front, 2);
		ext.resize(ext.size() + front, 0x16);
	}
	if (!name.empty()) {
		number(ext, 0, 2);
		number(ext, name.size() + 5, 2);
		number(ext, name.size() + 3, 2);
		ext.push_back(0);
		number(ext, name.size(), 2);
		ext.insert(ext.end(), name.begin(), name.end());
	}
	number(ext, 43, 2);
	number(ext, 3, 2);
	append(ext, {2, 3, 4});
	Data body{3, 3};
	body.resize(34, 7);
	body.push_back(32);
	body.resize(body.size() + 32, 9);
	number(body, 4, 2);
	append(body, {0x13, 1, 0x13, 2});
	append(body, {1, 0});
	number(body, ext.size(), 2);
	append(body, ext);
	Data out{1};
	number(out, body.size(), 3);
	append(out, body);
	return out;
}

inline Data records(const Data &handshake, std::size_t each = 16384) {
	Data out;
	for (std::size_t at = 0; at < handshake.size(); at += each) {
		const std::size_t n = std::min(each, handshake.size() - at);
		append(out, {22, 3, 1});
		number(out, n, 2);
		out.insert(out.end(), handshake.begin() + static_cast<std::ptrdiff_t>(at), handshake.begin() + static_cast<std::ptrdiff_t>(at + n));
	}
	return out;
}

inline Data tcp(std::uint32_t seq, std::uint8_t flags, const Data &payload) {
	Data d;
	number(d, 50000, 2);
	number(d, 443, 2);
	number(d, seq, 4);
	number(d, 0, 4);
	append(d, {0x60, flags});
	number(d, 0, 6);
	append(d, {1, 1, 1, 1});
	append(d, payload);
	return d;
}

inline Data packet4(const Data &inner, std::uint8_t protocol = 6) {
	Data d{0x45, 0};
	number(d, inner.size() + 20, 2);
	append(d, {0, 0, 0x40, 0, 64, protocol, 0, 0, 192, 168, 1, 9, 1, 2, 3, 4});
	append(d, inner);
	return d;
}

inline Data packet6(const Data &inner) {
	Data d{0x60, 0, 0, 0};
	number(d, inner.size(), 2);
	append(d, {6, 64});
	d.resize(40, 0x20);
	append(d, inner);
	return d;
}

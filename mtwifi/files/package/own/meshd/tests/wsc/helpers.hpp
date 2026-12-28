#pragma once

#include <string_view>

#include "settings.hpp"

namespace helpers {

inline mesh::Bytes from_hex(std::string_view text) {
	const auto digit = [](char c) { return static_cast<unsigned>(c <= '9' ? c - '0' : c - 'a' + 10); };
	mesh::Bytes result;
	for (std::size_t i = 0; i + 1 < text.size(); i += 2) result.push_back(static_cast<std::uint8_t>(digit(text[i]) << 4U | digit(text[i + 1])));
	return result;
}

// Value of the first attribute with this ID, empty when missing.
inline mesh::ByteView find(mesh::ByteView message, mesh::wsc::detail::Attribute wanted) {
	mesh::ByteView result;
	(void)mesh::wsc::detail::for_each_attribute(message, [&](auto id, mesh::ByteView value) {
		if (id != wanted) return true;
		result = value;
		return false;
	});
	return result;
}

// The message with the value of one attribute replaced.
inline mesh::Bytes replace(mesh::ByteView message, mesh::wsc::detail::Attribute wanted, mesh::ByteView replacement) {
	mesh::Writer out;
	(void)mesh::wsc::detail::for_each_attribute(message, [&](auto id, mesh::ByteView value) {
		mesh::wsc::detail::put(out, id, id == wanted ? replacement : value);
		return true;
	});
	return out.take();
}

}  // namespace helpers

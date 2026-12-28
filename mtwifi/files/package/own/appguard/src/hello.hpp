// What a connection wants to reach, read from its first bytes. No system calls.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace appguard {

using Bytes = std::span<const std::uint8_t>;

enum class Status { need_more, unknown, found };

struct Target {
	Status status = Status::unknown;
	std::string name; // lower case, only when found
};

// The server name of a TLS ClientHello or the host of a HTTP request.
Target read_target(Bytes data);

struct Segment {
	std::string flow; // addresses and ports
	std::uint32_t seq = 0;
	bool syn = false;
	Bytes payload;
};

// A TCP segment out of an IPv4 or IPv6 packet; nothing for anything else.
std::optional<Segment> read_segment(Bytes packet);

} // namespace appguard

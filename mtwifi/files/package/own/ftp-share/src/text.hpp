#pragma once
// Paths, commands and listings: everything that needs no system calls.

#include <cstdint>
#include <ctime>
#include <string>
#include <string_view>

namespace ftpshare {

struct Command {
	std::string verb;  // in capitals
	std::string argument;
};

[[nodiscard]] Command parse_command(std::string_view line);

// An absolute path without "." and "..", which cannot leave "/".
[[nodiscard]] std::string resolve(std::string_view current, std::string_view argument);

struct Entry {
	std::string name;
	bool directory{false};
	std::uint64_t size{0};
	std::time_t modified{0};
};

// One line for LIST, in the form of `ls -l`.
[[nodiscard]] std::string list_line(const Entry& entry, std::time_t now);
// One line for MLSD and MLST.
[[nodiscard]] std::string facts_line(const Entry& entry);
// YYYYMMDDHHMMSS in UTC
[[nodiscard]] std::string timestamp(std::time_t time);
// A path for reply 257: quotes are doubled.
[[nodiscard]] std::string quoted(std::string_view path);
// A name with a line break would forge lines of the protocol.
[[nodiscard]] bool printable(std::string_view name);

}  // namespace ftpshare

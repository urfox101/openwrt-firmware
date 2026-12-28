#pragma once
// Small readers for files, sysfs and interfaces.

#include <optional>
#include <string>
#include <vector>

#include "platform/port_table.hpp"
#include "platform/uci_text.hpp"

namespace mesh::platform {

// nullopt when missing, unreadable or longer than the limit.
[[nodiscard]] std::optional<std::string> read_file(const std::string& path, std::size_t limit = kMaxUciText);
[[nodiscard]] std::string read_line(const std::string& path);  // empty on error
[[nodiscard]] std::optional<UciPackage> read_uci_file(const std::string& path);

// Changes whenever a file is replaced or written.
struct FileStamp {
	std::int64_t inode{0}, size{-1}, seconds{0}, nanoseconds{0};
	bool operator==(const FileStamp&) const = default;
};
[[nodiscard]] FileStamp file_stamp(const std::string& path);

// Replaces a file of mode 0600 at once, also across a power failure. Creates its directory.
bool write_private_file(const std::string& path, std::string_view text);

[[nodiscard]] std::string interface_address(const std::string& name);  // IPv4, empty when there is none
[[nodiscard]] MacAddr interface_mac(const std::string& name);          // zero when unknown
// A port of the bridge that passes frames.
[[nodiscard]] bool forwarding(const std::string& bridge, const std::string& interface);
[[nodiscard]] bool in_bridge(const std::string& bridge, const std::string& interface);
[[nodiscard]] std::vector<InterfaceFacts> bridge_members(const std::string& bridge);
// The access point a station interface is connected to, by the old wireless extensions.
[[nodiscard]] std::optional<MacAddr> associated_bssid(const std::string& interface);

}  // namespace mesh::platform

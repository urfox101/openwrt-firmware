#pragma once
// Files of the running program.

#include <string>
#include <string_view>

#include "unique_fd.hpp"
#include "watcher.hpp"

namespace wandetect {

inline constexpr std::string_view kRunDirectory{"/var/run/wan-detect"};

[[nodiscard]] bool make_run_directory();
// Held by the one watcher as long as it runs.
[[nodiscard]] UniqueFd lock_watcher();

// Seconds since the boot: the clock of the router is wrong until it has reached a time server.
[[nodiscard]] Seconds uptime();

void write_status(const Status& status);
[[nodiscard]] std::string status_json();

[[nodiscard]] Memory read_memory();
void write_links(const Memory& memory);
void write_worked(const std::string& jack);  // to the flash, only when it is new

}  // namespace wandetect

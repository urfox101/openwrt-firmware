#pragma once
// The network devices as the kernel sees them.

#include "unique_fd.hpp"
#include "watcher.hpp"

namespace wandetect {

[[nodiscard]] std::vector<Jack> read_jacks();
// All MAC and IPv4 addresses of this router; lan is filled when with_lan is set.
[[nodiscard]] OwnAddresses read_own_addresses(bool with_lan);

// Becomes readable when a link or an address changes.
[[nodiscard]] UniqueFd open_link_monitor();
// Reads everything that waits there. False when it was only noise from the Wi-Fi driver.
[[nodiscard]] bool drain_link_monitor(int fd);

}  // namespace wandetect

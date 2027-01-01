#pragma once
// The network devices as the kernel sees them.

#include "unique_fd.hpp"
#include "watcher.hpp"

namespace wandetect {

[[nodiscard]] std::vector<Jack> read_jacks();
// The VLAN whose frames have no tag on the cable of this jack, 0 without VLANs. With VLANs
// on the bridge, the switch tags everything that it passes on to the processor.
[[nodiscard]] unsigned plain_vlan(const std::string& name);
// All MAC and IPv4 addresses of this router; lan is filled when with_lan is set.
[[nodiscard]] OwnAddresses read_own_addresses(bool with_lan);

// Becomes readable when a link or an address changes.
[[nodiscard]] UniqueFd open_link_monitor();
// Reads everything that waits there. False when it was only noise from the Wi-Fi driver.
[[nodiscard]] bool drain_link_monitor(int fd);

}  // namespace wandetect

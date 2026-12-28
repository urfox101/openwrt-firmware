#pragma once
// What the daemon changes in the bridge, and how it is undone.

namespace mesh::platform {

// Keeps the bridge from passing 1905 multicast and LLDP on by itself: the
// abstraction layer relays, and would see wrong neighbours otherwise.
bool install_bridge_guard();

// Takes the uplink out of the bridge and removes the rules, also those of the
// uplink module. Leaves an uplink alone that meshd did not set up.
void clean_up_bridge();

}  // namespace mesh::platform

#pragma once
// The two things needed from rtnetlink.

#include <string>

#include "mesh/platform.hpp"

namespace mesh::platform {

// Reports changes of interfaces and bridge members.
[[nodiscard]] UniqueFd open_link_monitor();
// Reads what is waiting. True when interfaces may have changed, also when messages were lost.
[[nodiscard]] bool drain_link_monitor(int fd);

bool leave_bridge(const std::string& interface);

}  // namespace mesh::platform

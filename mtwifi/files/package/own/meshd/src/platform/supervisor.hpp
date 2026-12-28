#pragma once
// A small parent process around the daemon. Whatever way the daemon ends, also
// by a crash, the parent cleans up: a wireless uplink left in the bridge without
// anybody watching it can close a loop through the whole home network.

#include <functional>

namespace mesh::platform {

inline constexpr int kRestart{75};  // the daemon wants to be started again at once

// Runs `daemon` in a child and `clean_up` after each end of it. Passes TERM, INT
// and HUP on. Returns the exit status of the child, 128 + n after signal n.
int supervise(const std::function<int()>& daemon, const std::function<void()>& clean_up);

}  // namespace mesh::platform

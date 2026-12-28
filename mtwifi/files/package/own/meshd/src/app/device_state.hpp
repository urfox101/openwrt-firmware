#pragma once
// What can be found out about this device without the running daemon.

#include <string>

#include "platform/status.hpp"

namespace mesh::app {

inline constexpr const char* kBridge{"br-lan"};
inline constexpr const char* kConfigFile{"/etc/config/meshd"};
inline constexpr const char* kWirelessFile{"/etc/config/wireless"};
inline constexpr const char* kBackhaulFile{"/etc/meshd/backhaul"};
inline constexpr const char* kLockFile{"/var/run/meshd.lock"};

#ifdef MESHD_VERSION
inline constexpr const char* kVersion{MESHD_VERSION};
#else
inline constexpr const char* kVersion{"0"};
#endif

[[nodiscard]] platform::DriverState read_driver_state();

// The reply to a request that no daemon answered: the state from the files for
// "status", otherwise an error. Both say whether it is running at all.
[[nodiscard]] std::string reply_without_daemon(bool status);

}  // namespace mesh::app

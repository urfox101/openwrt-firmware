#pragma once

#include <string>

#include "dns.hpp"

namespace timemachine {

// Announces the service at this network device until SIGTERM. Returns the exit code.
int announce(const std::string& device, const Service& service);

}  // namespace timemachine

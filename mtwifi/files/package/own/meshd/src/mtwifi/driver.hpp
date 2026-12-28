#pragma once
// The WifiDriver itself, on top of System, so that all of it runs in tests.

#include <memory>

#include "mesh/mtwifi.hpp"
#include "system.hpp"

namespace mesh::mtwifi {

[[nodiscard]] std::unique_ptr<WifiDriver> make_driver(WifiDriverOptions options, std::unique_ptr<System> system);

}  // namespace mesh::mtwifi

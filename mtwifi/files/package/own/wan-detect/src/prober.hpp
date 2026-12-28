#pragma once

#include "survey.hpp"

namespace wandetect {

// Asks at every connected jack, all at once, and listens for less than 4 seconds.
// Works for ports of a bridge too. Changes no configuration.
[[nodiscard]] std::vector<PortResult> probe_jacks(bool with_lan);

}  // namespace wandetect

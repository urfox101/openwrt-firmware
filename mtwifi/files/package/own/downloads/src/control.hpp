#pragma once
// The socket between the command line and the service.

#include <string>
#include <string_view>

#include "manager.hpp"

namespace downloads {

// Until SIGTERM. Returns the exit code.
int serve(Settings settings, const std::string& socket_path);
// Prints the answer. Returns the exit code.
int ask(const std::string& socket_path, std::string_view line, std::string_view data);

}  // namespace downloads

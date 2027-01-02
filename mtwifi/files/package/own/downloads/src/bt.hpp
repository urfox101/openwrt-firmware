#pragma once
// Downloads one torrent, in a process of its own.

#include <string>

#include "torrent.hpp"

namespace downloads {

struct Limits {
	unsigned down_kb{0};  // per second; 0: none
	unsigned up_kb{0};
	bool local{false};  // also connects to addresses at home, for tests
};

// Until everything is there, SIGTERM or an error. Returns the exit code.
int run_torrent(Torrent torrent, const std::string& directory, const Limits& limits, int progress);

}  // namespace downloads

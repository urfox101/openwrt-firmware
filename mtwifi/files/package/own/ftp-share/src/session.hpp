#pragma once
// One client, from the greeting to the end, in a process of its own.

#include <string>

namespace ftpshare {

struct Options {
	std::string root;
	std::string user;
	std::string hash;  // as crypt() makes it; empty lets nobody in
	bool read_only{false};
	unsigned short first_port{50000};  // for the data
	unsigned short last_port{50099};
};

// The process is already locked into the shared directory.
void run_session(int control, const Options& options);

}  // namespace ftpshare

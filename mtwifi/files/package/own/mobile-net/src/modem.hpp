#pragma once

#include <string>

#include "mbim.hpp"

namespace mobilenet {

struct Dial {
	std::string control;  // /dev/cdc-wdm0, or fd:<number> in tests
	std::string device;   // wwan0
	std::string script;   // told about every change
	std::string status;   // a file for the page
	std::string pin;
	bool roaming{false};
	Access access;
};

// Connects and stays until the connection is lost or SIGTERM comes. Returns the exit code.
int dial(const Dial& options);

}  // namespace mobilenet

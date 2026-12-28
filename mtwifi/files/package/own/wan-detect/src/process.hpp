#pragma once
// Runs a program without a shell and collects what it prints.

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wandetect {

struct ProcessResult {
	int status{-1};  // -1: not started, killed or too slow
	std::string output;

	[[nodiscard]] bool ok() const { return status == 0; }
};

// The input must fit into a pipe.
ProcessResult run_process(const std::vector<std::string>& arguments, std::string_view input = {}, std::chrono::seconds limit = std::chrono::seconds{10});

}  // namespace wandetect

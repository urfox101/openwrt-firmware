#pragma once
// Running programs with a time limit and something to do afterwards.

#include <functional>
#include <vector>

#include "system.hpp"

namespace mesh::mtwifi {

class Processes {
public:
	using Done = std::function<void(const ProcessResult&, Time)>;

	explicit Processes(System& system) : system_{system} {}
	~Processes() = default;
	Processes(const Processes&) = delete;
	Processes& operator=(const Processes&) = delete;

	// done is always called later from poll(), also when the start fails.
	void run(const std::vector<std::string>& arguments, std::string_view input, std::chrono::seconds limit, Time now, Done done = {});
	void poll(Time now);

private:
	struct Job {
		ProcessId id{0};
		Time deadline;
		Done done;
		bool stopped{false};
	};
	System& system_;
	std::vector<Job> jobs_;
};

}  // namespace mesh::mtwifi

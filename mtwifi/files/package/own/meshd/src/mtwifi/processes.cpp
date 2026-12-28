#include "processes.hpp"

#include <utility>

namespace mesh::mtwifi {

void Processes::run(const std::vector<std::string>& arguments, std::string_view input, std::chrono::seconds limit, Time now, Done done) {
	const auto id = system_.start(arguments, input);
	if (id == 0) log(LogLevel::error, "無法執行 " + arguments.front());
	jobs_.push_back({id, now + limit, std::move(done), false});
}

void Processes::poll(Time now) {
	std::vector<std::pair<Done, ProcessResult>> finished;
	std::erase_if(jobs_, [&](Job& job) {
		auto result = job.id == 0 ? std::optional<ProcessResult>{ProcessResult{}} : system_.result(job.id);
		if (!result) {
			if (now >= job.deadline && !job.stopped) {
				job.stopped = true;
				system_.stop(job.id);
			}
			return false;
		}
		finished.emplace_back(std::move(job.done), std::move(*result));
		return true;
	});
	// Only now, because these may start the next one.
	for (const auto& [done, result] : finished) {
		if (done) done(result, now);
	}
}

}  // namespace mesh::mtwifi

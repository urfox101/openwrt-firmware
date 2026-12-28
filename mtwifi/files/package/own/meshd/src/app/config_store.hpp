#pragma once
// Keeps the state that has to survive a restart in /etc/config/meshd. Writes
// only on a change, in the background, and checks what arrived.

#include <optional>

#include "platform/config.hpp"
#include "platform/process.hpp"

namespace mesh::app {

class ConfigStore {
public:
	explicit ConfigStore(platform::Config wanted) : wanted_{std::move(wanted)} {}

	void save(const platform::Config& config, Time now);
	void tick(Time now);
	void finish();  // before the daemon ends: waits a few seconds at most
	[[nodiscard]] bool failed() const { return failed_; }

private:
	static constexpr int kMaxFailures{5};
	void start(Time now);

	platform::Config wanted_;
	bool pending_{false};
	std::optional<platform::Process> process_;
	Time started_{};
	Time next_try_{};
	int failures_{0};
	bool failed_{false};
};

}  // namespace mesh::app

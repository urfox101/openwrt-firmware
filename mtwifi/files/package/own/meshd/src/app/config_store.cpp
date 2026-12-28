#include "config_store.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include "platform/system.hpp"

namespace mesh::app {
namespace {
constexpr const char* kFile{"/etc/config/meshd"};
constexpr const char* kStateDir{"/var/run/meshd-uci-state"};
constexpr const char* kStateFile{"/var/run/meshd-uci-state/meshd"};
constexpr std::chrono::seconds kLimit{10};
constexpr std::chrono::seconds kRetry{60};
}  // namespace

void ConfigStore::save(const platform::Config& config, Time now) {
	if (platform::same_saved_state(wanted_, config)) return;
	wanted_ = config;
	pending_ = true;
	failures_ = 0;
	next_try_ = now;
	tick(now);
}

void ConfigStore::tick(Time now) {
	if (process_) {
		if (!process_->poll()) {
			if (now - started_ < kLimit) return;
			process_->kill();
		}
		process_.reset();
	}
	if (pending_ && now >= next_try_) start(now);
}

// The file itself is asked what is missing, so this also finds out whether the
// last attempt worked. The exit status of `uci batch` does not tell.
void ConfigStore::start(Time now) {
	const auto package = platform::read_uci_file(kFile);
	const auto commands = package ? platform::save_commands(platform::read_config(*package).config, wanted_) : std::string{};
	if (package && commands.empty()) {
		pending_ = failed_ = false;
		return;
	}
	if (failures_ >= kMaxFailures) {
		pending_ = false;
		failed_ = true;
		log(LogLevel::error, "無法儲存 meshd 的設定");
		return;
	}
	if (package) {
		::mkdir(kStateDir, 0700);
		::unlink(kStateFile);
		process_ = platform::Process::start({"/sbin/uci", "-q", "-t", kStateDir, "batch"}, commands);
	}
	started_ = now;
	next_try_ = now + (failures_ == 0 ? std::chrono::seconds{1} : kRetry);
	++failures_;
}

void ConfigStore::finish() {
	if (process_) process_->wait(std::chrono::seconds{3});
	process_.reset();
	if (!pending_) return;
	start(Clock::now());
	if (process_) process_->wait(std::chrono::seconds{3});
	process_.reset();
}

}  // namespace mesh::app

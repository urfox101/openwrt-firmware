#include "platform/process.hpp"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <csignal>
#include <thread>

#include "mesh/platform.hpp"

namespace mesh::platform {

std::optional<Process> Process::start(const std::vector<std::string>& arguments, std::string_view input) {
	if (arguments.empty() || input.size() > kMaxProcessInput) return std::nullopt;
	std::array<int, 2> ends{-1, -1};
	if (::pipe2(ends.data(), O_CLOEXEC) != 0) return std::nullopt;
	UniqueFd reading{ends[0]};
	UniqueFd writing{ends[1]};
	// Written before the start: the pipe holds all of it.
	for (std::size_t done{0}; done < input.size();) {
		const ssize_t n{::write(writing.get(), input.data() + done, input.size() - done)};
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return std::nullopt;
		done += static_cast<std::size_t>(n);
	}
	writing.reset();

	std::vector<char*> argv;
	for (const auto& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
	argv.push_back(nullptr);
	std::string path{"PATH=/usr/sbin:/usr/bin:/sbin:/bin"};
	std::array<char*, 2> environment{path.data(), nullptr};

	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attributes;
	if (::posix_spawn_file_actions_init(&actions) != 0) return std::nullopt;
	if (::posix_spawnattr_init(&attributes) != 0) {
		::posix_spawn_file_actions_destroy(&actions);
		return std::nullopt;
	}
	// The daemon takes its signals through a descriptor, so they are blocked here but must not be there.
	sigset_t none;
	sigemptyset(&none);
	pid_t pid{-1};
	const bool started{::posix_spawn_file_actions_adddup2(&actions, reading.get(), STDIN_FILENO) == 0 &&
	                   ::posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) == 0 &&
	                   ::posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO) == 0 &&
	                   ::posix_spawnattr_setsigmask(&attributes, &none) == 0 && ::posix_spawnattr_setpgroup(&attributes, 0) == 0 &&
	                   ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETPGROUP) == 0 &&
	                   ::posix_spawnp(&pid, argv[0], &actions, &attributes, argv.data(), environment.data()) == 0};
	::posix_spawnattr_destroy(&attributes);
	::posix_spawn_file_actions_destroy(&actions);
	if (!started) return std::nullopt;
	return Process{pid};
}

Process& Process::operator=(Process&& other) noexcept {
	if (this != &other) {
		kill();
		pid_ = std::exchange(other.pid_, -1);
	}
	return *this;
}

std::optional<int> Process::poll() {
	if (pid_ < 0) return -1;
	int status{0};
	const pid_t result{::waitpid(pid_, &status, WNOHANG)};
	if (result == 0 || (result < 0 && errno == EINTR)) return std::nullopt;
	pid_ = -1;
	if (result < 0) return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

int Process::wait(std::chrono::milliseconds limit) {
	const auto end = std::chrono::steady_clock::now() + limit;
	for (;;) {
		if (const auto status = poll()) return *status;
		if (std::chrono::steady_clock::now() >= end) break;
		std::this_thread::sleep_for(std::chrono::milliseconds{5});
	}
	kill();
	return -1;
}

void Process::kill() {
	if (pid_ < 0) return;
	::kill(-pid_, SIGKILL);
	while (::waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {
	}
	pid_ = -1;
}

}  // namespace mesh::platform

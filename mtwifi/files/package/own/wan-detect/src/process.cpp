#include "process.hpp"

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <thread>

#include "unique_fd.hpp"

namespace wandetect {
namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t kMaxInput{32 * 1024};
constexpr std::size_t kMaxOutput{512 * 1024};

pid_t spawn(const std::vector<std::string>& arguments, int input, int output) {
	std::vector<char*> argv;
	for (const auto& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
	argv.push_back(nullptr);
	std::string path{"PATH=/usr/sbin:/usr/bin:/sbin:/bin"};
	std::array<char*, 2> environment{path.data(), nullptr};

	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attributes;
	if (::posix_spawn_file_actions_init(&actions) != 0) return -1;
	if (::posix_spawnattr_init(&attributes) != 0) {
		::posix_spawn_file_actions_destroy(&actions);
		return -1;
	}
	// The daemon blocks its signals and reads them from a descriptor.
	sigset_t none;
	sigemptyset(&none);
	pid_t pid{-1};
	const bool started{
	    ::posix_spawn_file_actions_adddup2(&actions, input, STDIN_FILENO) == 0 && ::posix_spawn_file_actions_adddup2(&actions, output, STDOUT_FILENO) == 0 &&
	    ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) == 0 && ::posix_spawnattr_setsigmask(&attributes, &none) == 0 &&
	    ::posix_spawnattr_setpgroup(&attributes, 0) == 0 && ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETPGROUP) == 0 &&
	    ::posix_spawnp(&pid, argv[0], &actions, &attributes, argv.data(), environment.data()) == 0};
	::posix_spawnattr_destroy(&attributes);
	::posix_spawn_file_actions_destroy(&actions);
	return started ? pid : -1;
}

}  // namespace

ProcessResult run_process(const std::vector<std::string>& arguments, std::string_view input, std::chrono::seconds limit) {
	ProcessResult result;
	std::array<int, 2> to{-1, -1};
	std::array<int, 2> from{-1, -1};
	if (arguments.empty() || input.size() > kMaxInput || ::pipe2(to.data(), O_CLOEXEC) != 0) return result;
	UniqueFd child_input{to[0]};
	UniqueFd our_output{to[1]};
	if (::pipe2(from.data(), O_CLOEXEC) != 0) return result;
	UniqueFd our_input{from[0]};
	UniqueFd child_output{from[1]};
	// Written before the start: the pipe holds all of it.
	for (std::size_t done{0}; done < input.size();) {
		const ssize_t n{::write(our_output.get(), input.data() + done, input.size() - done)};
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return result;
		done += static_cast<std::size_t>(n);
	}
	our_output.reset();

	const auto end = Clock::now() + limit;
	const pid_t pid{spawn(arguments, child_input.get(), child_output.get())};
	child_input.reset();
	child_output.reset();
	if (pid < 0) return result;

	// A script may leave a child behind that keeps the pipe open, so the exit counts, not the end of the output.
	bool open{true};
	bool complete{false};
	int status{0};
	while (Clock::now() < end) {
		if (open) {
			pollfd wait{our_input.get(), POLLIN, 0};
			if (::poll(&wait, 1, 50) > 0) {
				std::array<char, 4096> buffer;
				const ssize_t size{::read(our_input.get(), buffer.data(), buffer.size())};
				if (size > 0) {
					result.output.append(buffer.data(), static_cast<std::size_t>(size));
					if (result.output.size() > kMaxOutput) break;
					continue;
				}
				open = size < 0 && errno == EINTR;
			}
		} else {
			std::this_thread::sleep_for(std::chrono::milliseconds{5});
		}
		const pid_t ended{::waitpid(pid, &status, WNOHANG)};
		if (ended == pid) {
			complete = true;
			break;
		}
		if (ended < 0 && errno != EINTR) return result;
	}
	if (!complete) {
		::kill(-pid, SIGKILL);
		while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
		}
		return result;
	}
	result.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	return result;
}

}  // namespace wandetect

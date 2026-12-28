#include "platform/supervisor.hpp"

#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <ctime>
#include <exception>

#include "mesh/types.hpp"

namespace mesh::platform {
namespace {

constexpr int kStopSeconds{8};  // procd kills the whole service after 10

[[noreturn]] void run_child(const std::function<int()>& daemon, pid_t parent, const sigset_t& mask) {
	::prctl(PR_SET_PDEATHSIG, SIGTERM);
	::sigprocmask(SIG_SETMASK, &mask, nullptr);
	if (::getppid() != parent) ::_exit(1);  // it died before the line above
	int result{1};
	try {
		result = daemon();
	} catch (const std::exception& e) {
		log(LogLevel::error, std::string{"stopped: "} + e.what());
	}
	::_exit(result);
}

int wait_for(pid_t child, const sigset_t& signals, bool& stopping) {
	bool killed{false};
	timespec deadline{};
	for (;;) {
		int status{0};
		if (::waitpid(child, &status, WNOHANG) == child) return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
		timespec wait{1, 0};
		const int signal{::sigtimedwait(&signals, nullptr, &wait)};
		if (signal == SIGTERM || signal == SIGINT || signal == SIGHUP) {
			::kill(child, signal);
			if (signal != SIGHUP && !stopping) {
				stopping = true;
				::clock_gettime(CLOCK_MONOTONIC, &deadline);
				deadline.tv_sec += kStopSeconds;
			}
		}
		timespec now{};
		::clock_gettime(CLOCK_MONOTONIC, &now);
		if (stopping && !killed && now.tv_sec >= deadline.tv_sec) {
			::kill(child, SIGKILL);
			killed = true;
		}
	}
}

}  // namespace

int supervise(const std::function<int()>& daemon, const std::function<void()>& clean_up) {
	sigset_t signals, before;
	sigemptyset(&signals);
	for (const int signal : {SIGTERM, SIGINT, SIGHUP, SIGCHLD}) sigaddset(&signals, signal);
	::sigprocmask(SIG_BLOCK, &signals, &before);
	bool stopping{false};
	int result{kRestart};
	while (result == kRestart && !stopping) {
		const pid_t parent{::getpid()};
		const pid_t child{::fork()};
		if (child == 0) run_child(daemon, parent, before);
		result = child < 0 ? 1 : wait_for(child, signals, stopping);
		if (result > 128 && !stopping) log(LogLevel::error, "daemon ended by signal " + std::to_string(result - 128));
		clean_up();
	}
	::sigprocmask(SIG_SETMASK, &before, nullptr);
	return result;
}

}  // namespace mesh::platform

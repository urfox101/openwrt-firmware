#include <gtest/gtest.h>
#include <unistd.h>

#include <csignal>

#include "platform/supervisor.hpp"

using namespace mesh::platform;

TEST(Supervisor, CleansUpAfterEveryEnd) {
	int cleaned{0};
	const auto clean = [&] { ++cleaned; };
	EXPECT_EQ(supervise([] { return 4; }, clean), 4);
	EXPECT_EQ(supervise([]() -> int { throw std::runtime_error{"x"}; }, clean), 1);
	EXPECT_EQ(supervise(
	              [] {
		              ::signal(SIGKILL, SIG_DFL);
		              ::kill(::getpid(), SIGKILL);
		              return 0;
	              },
	              clean),
	          128 + SIGKILL);
	EXPECT_EQ(cleaned, 3);
}

TEST(Supervisor, StartsAgainOnRequest) {
	int starts{0};
	EXPECT_EQ(supervise([&] { return starts == 0 ? kRestart : 0; }, [&] { ++starts; }), 0);
	EXPECT_EQ(starts, 2);
}

TEST(Supervisor, PassesSignalsOn) {
	const auto daemon = [] {
		sigset_t set;
		sigemptyset(&set);
		sigaddset(&set, SIGTERM);
		::sigprocmask(SIG_BLOCK, &set, nullptr);
		::kill(::getppid(), SIGTERM);
		int signal{0};
		::sigwait(&set, &signal);
		return signal == SIGTERM ? 9 : 1;
	};
	EXPECT_EQ(supervise(daemon, [] {}), 9);
}

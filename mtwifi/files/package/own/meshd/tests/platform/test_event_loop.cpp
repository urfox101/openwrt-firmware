#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <csignal>

#include "mesh/platform.hpp"

using namespace mesh;
using namespace mesh::platform;

namespace {
std::array<UniqueFd, 2> connected_pair() {
	std::array<int, 2> fds{-1, -1};
	EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fds.data()), 0);
	return {UniqueFd{fds[0]}, UniqueFd{fds[1]}};
}
}  // namespace

TEST(EventLoop, TicksAndStops) {
	EventLoop loop;
	int ticks{0};
	loop.on_tick([&](Time) {
		if (++ticks == 3) loop.stop(7);
	});
	const auto start = Clock::now();
	EXPECT_EQ(loop.run(), 7);
	EXPECT_EQ(ticks, 3);
	EXPECT_GE(Clock::now() - start, std::chrono::milliseconds{500});
}

TEST(EventLoop, HandlersMayRemoveThemselvesAndOthers) {
	EventLoop loop;
	const auto a = connected_pair();
	const auto b = connected_pair();
	int calls{0};
	const auto handler = [&](std::uint32_t) {
		++calls;
		loop.remove(a[0].get());
		loop.remove(b[0].get());
	};
	ASSERT_TRUE(loop.add(a[0].get(), EPOLLIN, handler));
	ASSERT_TRUE(loop.add(b[0].get(), EPOLLIN, handler));
	EXPECT_FALSE(loop.add(a[0].get(), EPOLLIN, handler)) << "already there";
	ASSERT_EQ(::write(a[1].get(), "x", 1), 1);
	ASSERT_EQ(::write(b[1].get(), "x", 1), 1);
	loop.on_tick([&](Time) { loop.stop(0); });
	loop.run();
	EXPECT_EQ(calls, 1);
	EXPECT_FALSE(loop.modify(a[0].get(), EPOLLIN));
}

TEST(EventLoop, Signals) {
	EventLoop loop{{SIGHUP, SIGTERM}};
	std::vector<int> seen;
	loop.on_signal([&](int signal) {
		seen.push_back(signal);
		if (signal == SIGTERM) loop.stop(0);
	});
	::raise(SIGHUP);
	loop.on_tick([&](Time) { ::raise(SIGTERM); });
	loop.run();
	EXPECT_EQ(seen, (std::vector<int>{SIGHUP, SIGTERM}));
}

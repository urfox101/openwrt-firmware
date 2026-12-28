#include <gtest/gtest.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <filesystem>
#include <thread>

#include "platform/control_protocol.hpp"
#include "platform/control_socket.hpp"

using namespace mesh;
using namespace mesh::platform;

namespace {

struct ControlSocketTest : testing::Test {
	std::string path{(std::filesystem::temp_directory_path() / ("meshd-test-" + std::to_string(::getpid()) + ".sock")).string()};
	std::string big = std::string(600'000, 'a');
	EventLoop loop;
	ControlServer server{loop, path, [this](std::string_view line, Time) { return line == "big" ? big : "<" + std::string{line} + ">"; }};
	std::atomic<bool> stopping{false};
	std::thread thread;

	void SetUp() override {
		loop.on_tick([this](Time now) {
			server.tick(now);
			if (stopping) loop.stop(0);
		});
		thread = std::thread{[this] { loop.run(); }};
	}
	void TearDown() override {
		stopping = true;
		thread.join();
	}
	UniqueFd connect() const {
		UniqueFd fd{::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)};
		sockaddr_un address{};
		address.sun_family = AF_UNIX;
		path.copy(address.sun_path, sizeof address.sun_path - 1);
		EXPECT_EQ(::connect(fd.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address), 0);
		return fd;
	}
};

}  // namespace

TEST_F(ControlSocketTest, AnswersAndIsPrivate) {
	EXPECT_EQ(control_call(path, "hello"), "<hello>");
	EXPECT_EQ(control_call(path, ""), "<>");
	struct stat info {};
	ASSERT_EQ(::stat(path.c_str(), &info), 0);
	EXPECT_EQ(info.st_mode & 0777U, 0600U);
	EXPECT_FALSE(control_call(path + "x", "hello"));
}

TEST_F(ControlSocketTest, LongRepliesArriveWhole) { EXPECT_EQ(control_call(path, "big"), big); }

TEST_F(ControlSocketTest, TooLongRequest) {
	const auto reply = control_call(path, std::string(kMaxRequest + 2000, 'x'));
	ASSERT_TRUE(reply);
	EXPECT_FALSE(reply_ok(*reply));
}

TEST_F(ControlSocketTest, SilentClientsAreEndedAndDoNotBlockForever) {
	const auto a = connect();
	const auto b = connect();
	const auto c = connect();
	EXPECT_EQ(control_call(path, "hello"), "<hello>") << "others still get through";
	char byte{0};
	EXPECT_EQ(::recv(a.get(), &byte, 1, 0), 0) << "closed after the timeout";
	EXPECT_EQ(control_call(path, "hello"), "<hello>");
}

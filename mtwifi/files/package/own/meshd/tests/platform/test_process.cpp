#include <gtest/gtest.h>
#include <unistd.h>

#include <filesystem>

#include "platform/process.hpp"
#include "platform/system.hpp"

using namespace mesh::platform;
using namespace std::chrono_literals;

namespace {
int run(const std::vector<std::string>& arguments, std::string_view input = {}) {
	auto process = Process::start(arguments, input);
	return process ? process->wait(5s) : -2;
}
}  // namespace

TEST(Process, ExitStatus) {
	EXPECT_EQ(run({"/bin/sh", "-c", "exit 3"}), 3);
	EXPECT_EQ(run({"/bin/sh", "-c", "kill -TERM $$"}), 128 + 15);
	EXPECT_NE(run({"/does/not/exist"}), 0);
	EXPECT_EQ(run({}), -2);
}

TEST(Process, InputArrivesUnchanged) {
	const auto path = std::filesystem::temp_directory_path() / ("meshd-test-" + std::to_string(::getpid()));
	const std::string input{"set a='$(x) `y` \"z\"'\nsecond\n"};
	EXPECT_EQ(run({"/bin/sh", "-c", "cat > \"$1\"", "sh", path.string()}, input), 0);
	EXPECT_EQ(read_file(path.string()), input);
	EXPECT_EQ(read_line(path.string()), input.substr(0, input.find('\n')));
	EXPECT_FALSE(read_file(path.string(), 5)) << "longer than allowed";
	const auto before = file_stamp(path.string());
	EXPECT_EQ(before, file_stamp(path.string()));
	std::filesystem::remove(path);
	EXPECT_NE(before, file_stamp(path.string()));
	EXPECT_FALSE(read_file(path.string()));
}

TEST(Process, LargestInputDoesNotBlock) {
	EXPECT_EQ(run({"/bin/sh", "-c", "cat >/dev/null"}, std::string(kMaxProcessInput, 'x')), 0);
	EXPECT_EQ(run({"/bin/sh", "-c", "exit 0"}, std::string(kMaxProcessInput, 'x')), 0) << "input not read";
	EXPECT_FALSE(Process::start({"/bin/sh"}, std::string(kMaxProcessInput + 1, 'x')));
}

TEST(Process, IsEndedAfterTheLimit) {
	auto process = Process::start({"/bin/sleep", "60"}, {});
	ASSERT_TRUE(process);
	EXPECT_FALSE(process->poll());
	EXPECT_EQ(process->wait(50ms), -1);
	EXPECT_EQ(process->poll(), -1);
}

TEST(PrivateFile, ReplacesAtOnceAndIsPrivate) {
	const auto directory = std::filesystem::temp_directory_path() / ("meshd-test-dir-" + std::to_string(::getpid()));
	const auto path = directory / "uplink";
	ASSERT_TRUE(write_private_file(path.string(), "one\n"));
	ASSERT_TRUE(write_private_file(path.string(), "two\n"));
	EXPECT_EQ(read_file(path.string()), "two\n");
	EXPECT_EQ(std::filesystem::status(path).permissions(), std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
	EXPECT_EQ(std::distance(std::filesystem::directory_iterator{directory}, {}), 1) << "nothing left over";
	std::filesystem::remove_all(directory);
	EXPECT_FALSE(write_private_file("/proc/nowhere/file", "x"));
}

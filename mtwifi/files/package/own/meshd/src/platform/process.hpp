#pragma once
// Runs a program without a shell. Its input may contain secrets, its arguments must not.

#include <sys/types.h>

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mesh::platform {

inline constexpr std::size_t kMaxProcessInput{32 * 1024};  // fits into a pipe, so writing it never waits

class Process {
public:
	// arguments[0] is a full path or looked up in PATH. nullopt when it could not be started.
	[[nodiscard]] static std::optional<Process> start(const std::vector<std::string>& arguments, std::string_view input);

	Process(Process&& other) noexcept : pid_{std::exchange(other.pid_, -1)} {}
	Process& operator=(Process&& other) noexcept;
	~Process() { kill(); }

	// The exit status once it has ended (128 + n after signal n), never waits.
	[[nodiscard]] std::optional<int> poll();
	// Waits at most this long, then ends it and returns -1.
	int wait(std::chrono::milliseconds limit);
	void kill();

private:
	explicit Process(pid_t pid) : pid_{pid} {}
	pid_t pid_{-1};
};

}  // namespace mesh::platform

#pragma once
// Small helpers around system calls.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace downloads {

class Fd {
public:
	Fd() = default;
	explicit Fd(int fd) : fd_{fd} {}
	Fd(const Fd&) = delete;
	Fd& operator=(const Fd&) = delete;
	Fd(Fd&& other) noexcept : fd_{std::exchange(other.fd_, -1)} {}
	Fd& operator=(Fd&& other) noexcept {
		if (this != &other) reset(std::exchange(other.fd_, -1));
		return *this;
	}
	~Fd() { reset(); }
	void reset(int fd = -1);
	[[nodiscard]] int get() const { return fd_; }
	[[nodiscard]] explicit operator bool() const { return fd_ >= 0; }

private:
	int fd_{-1};
};

[[nodiscard]] std::optional<std::string> read_file(const std::string& path, std::size_t limit);
// Whoever reads it finds the old file or the new one, never half of it.
bool write_file(const std::string& path, std::string_view text);
[[nodiscard]] std::int64_t now_ms();  // of a clock that never jumps
// For names that come from other people: control characters and broken UTF-8 as well.
[[nodiscard]] std::string json_text(std::string_view text);

// The progress of one download, which its process writes to a pipe of the manager.
struct Progress {
	std::string state{};  // metadata, checking, active
	std::string name{};
	std::uint64_t size{0};
	std::uint64_t done{0};
	std::uint64_t sent{0};
	unsigned peers{0};
	std::string error{};
};

// One record; it ends with an empty line.
[[nodiscard]] std::string to_text(const Progress& progress);
[[nodiscard]] Progress progress_from(std::string_view text);
// Dropped when the manager does not keep up: the next one tells more anyway.
void report(int fd, const Progress& progress);

}  // namespace downloads

#pragma once

#include <unistd.h>

#include <utility>

namespace wandetect {

class UniqueFd {
public:
	UniqueFd() = default;
	explicit UniqueFd(int fd) : fd_{fd} {}
	UniqueFd(UniqueFd&& other) noexcept : fd_{std::exchange(other.fd_, -1)} {}
	UniqueFd& operator=(UniqueFd&& other) noexcept {
		if (this != &other) {
			reset();
			fd_ = std::exchange(other.fd_, -1);
		}
		return *this;
	}
	~UniqueFd() { reset(); }

	void reset() {
		if (fd_ >= 0) ::close(fd_);
		fd_ = -1;
	}
	[[nodiscard]] int get() const { return fd_; }
	explicit operator bool() const { return fd_ >= 0; }

private:
	int fd_{-1};
};

}  // namespace wandetect

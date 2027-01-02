#pragma once
// Asks a tracker who else has the torrent. Names are looked up and answers awaited in a
// process of its own, so the transfer goes on meanwhile.

#include <sys/types.h>

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "sha1.hpp"
#include "system.hpp"

namespace downloads {

struct Address {
	std::array<std::uint8_t, 4> ip{};
	std::uint16_t port{0};
	auto operator<=>(const Address&) const = default;
};

// Whether it is a place in the internet. A tracker could name devices at home.
[[nodiscard]] bool is_public(const Address& address);

struct Announce {
	Digest hash{};
	std::array<std::uint8_t, 20> id{};
	std::uint64_t received{0};
	std::uint64_t sent{0};
	std::uint64_t left{0};
	enum class Event : std::uint8_t { none, completed, started, stopped } event{Event::none};
};

struct Answer {
	int interval{1800};
	std::vector<Address> peers;
};

class Request {
public:
	Request(const std::string& url, const Announce& announce);
	Request(const Request&) = delete;
	Request& operator=(const Request&) = delete;
	~Request();
	[[nodiscard]] int fd() const { return out_.get(); }
	// True when there is nothing more to come; then result() is final.
	[[nodiscard]] bool read();
	[[nodiscard]] std::optional<Answer> result() const;

private:
	pid_t child_{-1};
	Fd out_;
	std::string text_;
};

}  // namespace downloads

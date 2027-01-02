#pragma once
// The messages of MBIM 1.0 that are needed for a connection. Everything is little endian.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mobilenet {

using Bytes = std::vector<std::uint8_t>;

enum class Cid : std::uint32_t { ready = 2, radio = 3, pin = 4, registration = 9, packet = 10, signal = 11, connect = 12, ip = 15 };

[[nodiscard]] std::uint32_t get32(std::span<const std::uint8_t> data, std::size_t at);  // 0 outside of it

[[nodiscard]] Bytes open_message(std::uint32_t transaction, std::uint32_t longest);
[[nodiscard]] Bytes close_message(std::uint32_t transaction);
[[nodiscard]] Bytes command_message(std::uint32_t transaction, Cid cid, bool set, const Bytes& body);

struct Message {
	enum class Kind : std::uint8_t { opened, closed, done, indication, error };
	Kind kind{Kind::error};
	std::uint32_t transaction{0};
	std::uint32_t status{0};
	Cid cid{};
	bool basic{false};  // belongs to the service for connections
	Bytes body;
};

// Puts together what arrives in several parts.
class Assembler {
public:
	[[nodiscard]] std::optional<Message> add(std::span<const std::uint8_t> packet);

private:
	Bytes parts_;
	std::uint32_t total_{0};
	std::uint32_t next_{0};
};

struct Access {
	std::string apn;
	std::string user;
	std::string password;
	std::string auth;  // none, pap, chap
};

[[nodiscard]] Bytes radio_on();
[[nodiscard]] Bytes enter_pin(std::string_view pin);
[[nodiscard]] Bytes attach();
[[nodiscard]] Bytes connect_body(bool on, const Access& access);
[[nodiscard]] Bytes ip_query();

// A text of the modem, whose place and length are written at this position.
[[nodiscard]] std::string text_at(std::span<const std::uint8_t> body, std::size_t at);

struct IpSettings {
	std::string address;  // empty: to be asked for with DHCP
	unsigned prefix{32};
	std::string gateway;
	std::vector<std::string> dns;
	unsigned mtu{0};
};
[[nodiscard]] IpSettings parse_ip(std::span<const std::uint8_t> body);

}  // namespace mobilenet

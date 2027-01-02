#pragma once
// Just enough of DNS for an mDNS responder (RFC 6762): reads questions, writes records.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace timemachine {

using Bytes = std::vector<std::uint8_t>;
using Ipv4 = std::array<std::uint8_t, 4>;

enum Type : std::uint16_t { kA = 1, kPtr = 12, kTxt = 16, kSrv = 33, kAny = 255 };

// The parts of a name. An instance such as "TX-AX6000" may contain dots, so names are never one string.
using Name = std::vector<std::string>;

struct Question {
	Name name;
	std::uint16_t type{0};
	bool unicast{false};
};

struct Query {
	std::uint16_t id{0};
	std::vector<Question> questions;
};

struct Record {
	Name name;
	Type type{kA};
	bool unique{false};  // nobody else has one of this name
	std::uint32_t ttl{120};
	Bytes data;
};

// nullopt for answers and for everything that is broken.
[[nodiscard]] std::optional<Query> parse_query(std::span<const std::uint8_t> packet);
[[nodiscard]] bool same_name(const Name& a, const Name& b);
[[nodiscard]] bool matches(const Question& question, const Record& record);

[[nodiscard]] Bytes name_data(const Name& name);
[[nodiscard]] Bytes srv_data(std::uint16_t port, const Name& host);
[[nodiscard]] Bytes txt_data(std::span<const std::string> texts);

// legacy: the question of a client that knows only ordinary DNS, which is repeated in the answer.
[[nodiscard]] Bytes build_answer(std::span<const Record> records, std::uint16_t id = 0, const Question* legacy = nullptr);

struct Service {
	std::string host;   // without ".local"
	std::string share;  // the name of the share in Samba
};

[[nodiscard]] std::vector<Record> records_of(const Service& service, std::span<const Ipv4> addresses);

}  // namespace timemachine

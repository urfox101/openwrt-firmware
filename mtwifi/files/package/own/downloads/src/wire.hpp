#pragma once
// The messages between two BitTorrent clients (BEP 3, 9, 10, 11).

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "sha1.hpp"
#include "tracker.hpp"

namespace downloads::wire {

inline constexpr std::size_t kHandshake{68};
inline constexpr std::uint32_t kBlock{16384};
inline constexpr std::uint32_t kLongest{1024 * 1024 + 16};
inline constexpr std::uint8_t kOurMetadata{1};  // the numbers that others use towards us
inline constexpr std::uint8_t kOurPeers{2};

enum Id : std::uint8_t { kChoke, kUnchoke, kInterested, kNotInterested, kHave, kBitfield, kRequest, kPiece, kCancel, kExtended = 20 };

struct Block {
	std::uint32_t piece{0};
	std::uint32_t offset{0};
	std::uint32_t length{0};
	auto operator<=>(const Block&) const = default;
};

struct Hello {
	Digest hash{};
	std::array<std::uint8_t, 20> id{};
	bool extended{false};
};

[[nodiscard]] std::string handshake(const Digest& hash, const std::array<std::uint8_t, 20>& id);
[[nodiscard]] std::optional<Hello> parse_handshake(std::string_view text);

[[nodiscard]] std::uint32_t get32(std::string_view text, std::size_t at);
[[nodiscard]] std::string message(Id id, std::string_view body = {});
[[nodiscard]] std::string have(std::uint32_t piece);
[[nodiscard]] std::string request(Id id, const Block& block);
[[nodiscard]] std::optional<Block> parse_request(std::string_view body);

struct Extensions {
	std::uint8_t metadata{0};  // the number of this message for the other side; 0: does not know it
	std::uint32_t metadata_size{0};
};
[[nodiscard]] std::string extended_handshake(bool peers);
[[nodiscard]] std::optional<Extensions> parse_extensions(std::string_view body);
[[nodiscard]] std::string metadata_message(std::uint8_t id, int type, std::uint32_t piece);

struct MetadataPart {
	std::int64_t type{0};  // 0 request, 1 data, 2 no
	std::int64_t piece{0};
	std::string_view data;
};
[[nodiscard]] std::optional<MetadataPart> parse_metadata(std::string_view body);
[[nodiscard]] std::vector<Address> compact_addresses(std::string_view text);
[[nodiscard]] std::vector<Address> parse_peers(std::string_view body);

}  // namespace downloads::wire

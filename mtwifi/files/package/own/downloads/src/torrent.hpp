#pragma once
// What a torrent file or a magnet link says.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "sha1.hpp"

namespace downloads {

struct File {
	std::string path;  // relative, without ".."
	std::uint64_t size{0};
};

struct Info {
	std::string name;
	std::uint32_t piece_size{0};
	std::uint64_t size{0};
	std::vector<Digest> pieces;
	std::vector<File> files;
	bool closed{false};  // "private": only its trackers may tell who has it
};

struct Torrent {
	Digest hash{};
	std::string name;
	std::vector<std::string> trackers;
	std::optional<Info> info;  // missing in a magnet link, it then comes from the others
};

// The dictionary "info" alone, whose hash names the torrent.
[[nodiscard]] std::optional<Info> parse_info(std::string_view text);
[[nodiscard]] std::optional<Torrent> parse_torrent(std::string_view text);
[[nodiscard]] std::optional<Torrent> parse_magnet(std::string_view link);

[[nodiscard]] std::string percent_decode(std::string_view text);
[[nodiscard]] std::string percent_encode(std::span<const std::uint8_t> data);
// A single name for a file that is safe on every file system; "download" when nothing is left.
[[nodiscard]] std::string safe_name(std::string_view text);

}  // namespace downloads

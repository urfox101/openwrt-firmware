#pragma once
// The data format of BitTorrent. Values refer to the text they were read from.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace downloads {

struct Value {
	enum class Kind : std::uint8_t { number, text, list, dictionary };
	Kind kind{Kind::number};
	std::int64_t number{0};
	std::string_view text;
	std::string_view raw;  // everything, as it was written
	std::vector<Value> list;
	std::vector<std::pair<std::string_view, Value>> dictionary;

	// nullptr when it is missing or of another kind
	[[nodiscard]] const Value* find(std::string_view key, Kind wanted) const;
	[[nodiscard]] std::string_view text_of(std::string_view key) const;
	[[nodiscard]] std::optional<std::int64_t> number_of(std::string_view key) const;
};

// Reads one value from the start of the text; used gets its length.
[[nodiscard]] std::optional<Value> decode(std::string_view text, std::size_t* used = nullptr);
[[nodiscard]] std::string encode(std::string_view text);
[[nodiscard]] std::string encode(std::int64_t number);

}  // namespace downloads

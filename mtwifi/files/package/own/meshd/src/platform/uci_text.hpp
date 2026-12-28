#pragma once
// Reads the text of a file in /etc/config. Writing goes through `uci batch`.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mesh::platform {

struct UciOption {
	std::string name;
	std::vector<std::string> values;  // exactly one for "option"
	bool is_list{false};
};

struct UciSection {
	std::string type;
	std::string name;  // empty when anonymous
	std::vector<UciOption> options;

	[[nodiscard]] const UciOption* find(std::string_view option) const;
	// Last value, or the fallback when the option is missing.
	[[nodiscard]] std::string get(std::string_view option, std::string_view fallback = {}) const;
	[[nodiscard]] bool flag(std::string_view option, bool fallback) const;
	// The values of a list; an option is split at white space, as uci scripts do.
	[[nodiscard]] std::vector<std::string> list(std::string_view option) const;
};

struct UciPackage {
	std::vector<UciSection> sections;

	[[nodiscard]] const UciSection* find(std::string_view name) const;
};

inline constexpr std::size_t kMaxUciText{256 * 1024};

// nullopt when the uci tools would refuse the file as well: a half-understood
// configuration is worse than none.
[[nodiscard]] std::optional<UciPackage> parse_uci(std::string_view text);

// The value quoted for a line of `uci batch`. nullopt for control characters,
// which could end the line early.
[[nodiscard]] std::optional<std::string> uci_quote(std::string_view value);

}  // namespace mesh::platform

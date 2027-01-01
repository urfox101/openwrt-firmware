#pragma once
// Reads what `uci show` prints and works out the changes that make a jack the WAN port.

#include <map>
#include <optional>
#include <span>

#include "types.hpp"

namespace wandetect {

struct UciSection {
	std::string id;  // as uci writes it: "wan" or "@device[0]"
	std::string type;
	std::map<std::string, std::vector<std::string>, std::less<>> options;

	// The first value, empty when there is none.
	[[nodiscard]] std::string_view get(std::string_view option) const;
	// All words of all values: lists were written as one string in the past.
	[[nodiscard]] std::vector<std::string> words(std::string_view option) const;
	bool operator==(const UciSection&) const = default;
};

using UciPackage = std::vector<UciSection>;

[[nodiscard]] std::optional<UciPackage> parse_uci_show(std::string_view text, std::string_view package);
[[nodiscard]] const UciSection* find_section(const UciPackage& package, std::string_view id);

struct UciEdit {
	std::string section;
	std::string option;
	std::vector<std::string> values;
	bool list{false};
	bool replaces{true};  // for lists: there is an old one to delete
};

// The jack that network.wan uses now; empty when it is another device or there is no such network.
[[nodiscard]] std::string wan_jack(const UciPackage& network);
// Same, but empty too while that jack still belongs to the LAN bridge, as in access point mode.
[[nodiscard]] std::string separate_wan_jack(const UciPackage& network);

struct AssignPlan {
	std::string error;  // when set, nothing may be changed
	bool has_wan{false};
	std::vector<UciEdit> network;
	std::vector<UciEdit> system;

	[[nodiscard]] bool empty() const { return network.empty() && system.empty(); }
};

// present: the jacks that this router has.
[[nodiscard]] AssignPlan plan_assign(const UciPackage& network, const UciPackage& system, std::string_view jack, std::span<const std::string> present);

// The package after the changes, to compare with what uci has made of them.
[[nodiscard]] UciPackage apply(UciPackage package, const std::vector<UciEdit>& edits);
// Input for `uci batch`, without the commit.
[[nodiscard]] std::string batch_text(std::string_view package, const std::vector<UciEdit>& edits);

}  // namespace wandetect

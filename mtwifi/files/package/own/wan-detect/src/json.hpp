#pragma once
// The little JSON this program writes, and the top level of what ubus prints.

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace wandetect {

// With quotes. Only ASCII comes out, whatever goes in.
[[nodiscard]] std::string json_quote(std::string_view text);

// Members of the outer object that are strings, numbers, true, false or null, as
// text. Nested values are skipped. nullopt when the text is not an object.
[[nodiscard]] std::optional<std::map<std::string, std::string>> json_scalars(std::string_view text);

}  // namespace wandetect

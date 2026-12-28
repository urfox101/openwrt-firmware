#pragma once
// The little JSON the control socket needs: a writer that takes any octets, and
// a strict reader for one flat object.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "mesh/bytes.hpp"

namespace mesh::platform {

// With quotes. Invalid UTF-8 becomes U+FFFD, control characters are escaped.
[[nodiscard]] std::string json_quote(std::string_view text);

class JsonWriter {
public:
	JsonWriter& begin_object() { return open('{'); }
	JsonWriter& end_object() { return close('}'); }
	JsonWriter& begin_array() { return open('['); }
	JsonWriter& end_array() { return close(']'); }
	JsonWriter& key(std::string_view name);

	JsonWriter& text(std::string_view value);
	JsonWriter& number(std::int64_t value);
	JsonWriter& boolean(bool value);
	JsonWriter& null();
	JsonWriter& mac(const MacAddr& value) { return text(value.str()); }

	JsonWriter& field(std::string_view name, std::string_view value) { return key(name).text(value); }
	JsonWriter& field(std::string_view name, const char* value) { return key(name).text(value); }
	JsonWriter& field(std::string_view name, const MacAddr& value) { return key(name).mac(value); }
	JsonWriter& field(std::string_view name, bool value) { return key(name).boolean(value); }
	JsonWriter& field(std::string_view name, std::int64_t value) { return key(name).number(value); }
	JsonWriter& field(std::string_view name, int value) { return key(name).number(value); }

	[[nodiscard]] std::string take() { return std::move(out_); }

private:
	JsonWriter& open(char bracket);
	JsonWriter& close(char bracket);
	void separate();

	std::string out_;
	std::vector<bool> has_items_;
	bool after_key_{false};
};

using JsonValue = std::variant<bool, std::int64_t, std::string>;
using JsonFields = std::map<std::string, JsonValue, std::less<>>;

// Strings, whole numbers and booleans only; no nesting, no repeated names, at
// most 16 members.
[[nodiscard]] std::optional<JsonFields> parse_flat_json(std::string_view text);

}  // namespace mesh::platform

#include "platform/json.hpp"

#include <charconv>

namespace mesh::platform {
namespace {

constexpr std::size_t kMaxMembers{16};
constexpr std::string_view kReplacement{"\xEF\xBF\xBD"};

// Length of the valid UTF-8 sequence at the start of the text, 0 when invalid.
std::size_t utf8_length(std::string_view text) {
	const auto at = [&](std::size_t i) { return static_cast<unsigned>(static_cast<unsigned char>(text[i])); };
	const unsigned first{at(0)};
	if (first < 0x80) return 1;
	std::size_t length{0};
	unsigned low{0x80}, high{0xBF};  // bounds of the second octet exclude overlong forms and surrogates
	if (first >= 0xC2 && first <= 0xDF) {
		length = 2;
	} else if (first >= 0xE0 && first <= 0xEF) {
		length = 3;
		if (first == 0xE0) low = 0xA0;
		if (first == 0xED) high = 0x9F;
	} else if (first >= 0xF0 && first <= 0xF4) {
		length = 4;
		if (first == 0xF0) low = 0x90;
		if (first == 0xF4) high = 0x8F;
	} else {
		return 0;
	}
	if (text.size() < length || at(1) < low || at(1) > high) return 0;
	for (std::size_t i{2}; i < length; ++i) {
		if (at(i) < 0x80 || at(i) > 0xBF) return 0;
	}
	return length;
}

void append_utf8(std::string& out, unsigned code) {
	if (code < 0x80) {
		out.push_back(static_cast<char>(code));
	} else if (code < 0x800) {
		out.push_back(static_cast<char>(0xC0U | code >> 6U));
		out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
	} else {
		out.push_back(static_cast<char>(0xE0U | code >> 12U));
		out.push_back(static_cast<char>(0x80U | (code >> 6U & 0x3FU)));
		out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
	}
}

class Parser {
public:
	explicit Parser(std::string_view text) : text_{text} {}

	std::optional<JsonFields> run() {
		JsonFields fields;
		if (!take('{')) return std::nullopt;
		if (!take('}')) {
			do {
				std::string name;
				skip_space();
				if (!string(name) || !take(':')) return std::nullopt;
				auto value = this->value();
				if (!value || fields.size() >= kMaxMembers || !fields.emplace(std::move(name), std::move(*value)).second) return std::nullopt;
			} while (take(','));
			if (!take('}')) return std::nullopt;
		}
		skip_space();
		if (!text_.empty()) return std::nullopt;
		return fields;
	}

private:
	void skip_space() {
		while (!text_.empty() && (text_[0] == ' ' || text_[0] == '\t' || text_[0] == '\r' || text_[0] == '\n')) text_.remove_prefix(1);
	}

	bool take(char c) {
		skip_space();
		if (text_.empty() || text_[0] != c) return false;
		text_.remove_prefix(1);
		return true;
	}

	bool word(std::string_view expected) {
		if (!text_.starts_with(expected)) return false;
		text_.remove_prefix(expected.size());
		return true;
	}

	std::optional<JsonValue> value() {
		skip_space();
		if (word("true")) return JsonValue{true};
		if (word("false")) return JsonValue{false};
		if (text_.starts_with('"')) {
			std::string result;
			if (!string(result)) return std::nullopt;
			return JsonValue{std::move(result)};
		}
		std::int64_t number{0};
		const char* const end{text_.data() + text_.size()};
		const auto [rest, error] = std::from_chars(text_.data(), end, number);
		if (error != std::errc{}) return std::nullopt;
		text_.remove_prefix(static_cast<std::size_t>(rest - text_.data()));
		return JsonValue{number};
	}

	bool string(std::string& out) {
		if (!word("\"")) return false;
		while (!text_.empty()) {
			const char c{text_[0]};
			if (c == '"') {
				text_.remove_prefix(1);
				return true;
			}
			if (static_cast<unsigned char>(c) < 0x20) return false;
			if (c == '\\') {
				if (!escape(out)) return false;
				continue;
			}
			const std::size_t length{utf8_length(text_)};
			if (length == 0) return false;
			out.append(text_.substr(0, length));
			text_.remove_prefix(length);
		}
		return false;
	}

	bool escape(std::string& out) {
		if (text_.size() < 2) return false;
		const char kind{text_[1]};
		text_.remove_prefix(2);
		if (kind == 'u') {
			unsigned code{0};
			if (text_.size() < 4) return false;
			const auto [rest, error] = std::from_chars(text_.data(), text_.data() + 4, code, 16);
			// No request needs characters outside the basic plane, so no surrogates.
			if (error != std::errc{} || rest != text_.data() + 4 || (code >= 0xD800 && code <= 0xDFFF)) return false;
			text_.remove_prefix(4);
			append_utf8(out, code);
			return true;
		}
		constexpr std::string_view kinds{"\"\\/bfnrt"};
		constexpr std::string_view values{"\"\\/\b\f\n\r\t"};
		const auto index = kinds.find(kind);
		if (index == std::string_view::npos) return false;
		out.push_back(values[index]);
		return true;
	}

	std::string_view text_;
};

}  // namespace

std::string json_quote(std::string_view text) {
	constexpr std::string_view digits{"0123456789abcdef"};
	std::string out{"\""};
	while (!text.empty()) {
		const auto c = static_cast<unsigned char>(text[0]);
		std::size_t length{1};
		if (c == '"' || c == '\\') {
			out.push_back('\\');
			out.push_back(text[0]);
		} else if (c < 0x20 || c == 0x7F) {
			out += "\\u00";
			out.push_back(digits[c >> 4U]);
			out.push_back(digits[c & 0xFU]);
		} else if (length = utf8_length(text); length > 0) {
			out.append(text.substr(0, length));
		} else {
			out += kReplacement;
			length = 1;
		}
		text.remove_prefix(length);
	}
	out.push_back('"');
	return out;
}

void JsonWriter::separate() {
	if (after_key_) {
		after_key_ = false;
		return;
	}
	if (has_items_.empty()) return;
	if (has_items_.back()) out_.push_back(',');
	has_items_.back() = true;
}

JsonWriter& JsonWriter::open(char bracket) {
	separate();
	out_.push_back(bracket);
	has_items_.push_back(false);
	return *this;
}

JsonWriter& JsonWriter::close(char bracket) {
	has_items_.pop_back();
	out_.push_back(bracket);
	return *this;
}

JsonWriter& JsonWriter::key(std::string_view name) {
	separate();
	out_ += json_quote(name);
	out_.push_back(':');
	after_key_ = true;
	return *this;
}

JsonWriter& JsonWriter::text(std::string_view value) {
	separate();
	out_ += json_quote(value);
	return *this;
}

JsonWriter& JsonWriter::number(std::int64_t value) {
	separate();
	out_ += std::to_string(value);
	return *this;
}

JsonWriter& JsonWriter::boolean(bool value) {
	separate();
	out_ += value ? "true" : "false";
	return *this;
}

JsonWriter& JsonWriter::null() {
	separate();
	out_ += "null";
	return *this;
}

std::optional<JsonFields> parse_flat_json(std::string_view text) { return Parser{text}.run(); }

}  // namespace mesh::platform

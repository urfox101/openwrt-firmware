#include "json.hpp"

namespace wandetect {
namespace {

class Scanner {
public:
	explicit Scanner(std::string_view text) : text_{text} {}

	std::optional<std::map<std::string, std::string>> run() {
		std::map<std::string, std::string> result;
		if (!take('{')) return std::nullopt;
		if (take('}')) return result;
		do {
			std::string name;
			std::string value;
			space();
			if (!string(name) || !take(':')) return std::nullopt;
			space();
			if (at_ >= text_.size()) return std::nullopt;
			if (text_[at_] == '{' || text_[at_] == '[') {
				if (!skip_nested()) return std::nullopt;
				continue;
			}
			if (text_[at_] == '"' ? !string(value) : !word(value)) return std::nullopt;
			result.insert_or_assign(std::move(name), std::move(value));
		} while (take(','));
		if (!take('}')) return std::nullopt;
		return result;
	}

private:
	void space() {
		while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\n' || text_[at_] == '\r')) ++at_;
	}

	bool take(char c) {
		space();
		if (at_ >= text_.size() || text_[at_] != c) return false;
		++at_;
		return true;
	}

	// Escaped characters stay as they are, no name or value used here has any.
	bool string(std::string& out) {
		if (at_ >= text_.size() || text_[at_] != '"') return false;
		for (++at_; at_ < text_.size(); ++at_) {
			if (text_[at_] == '"') {
				++at_;
				return true;
			}
			if (text_[at_] == '\\') {
				out.push_back(text_[at_]);
				if (++at_ >= text_.size()) return false;
			}
			out.push_back(text_[at_]);
		}
		return false;
	}

	bool word(std::string& out) {
		while (at_ < text_.size() && std::string_view{",}] \t\r\n"}.find(text_[at_]) == std::string_view::npos) out.push_back(text_[at_++]);
		return !out.empty();
	}

	bool skip_nested() {
		std::size_t depth{0};
		std::string ignored;
		while (at_ < text_.size()) {
			const char c{text_[at_]};
			if (c == '"') {
				if (!string(ignored)) return false;
				ignored.clear();
				continue;
			}
			++at_;
			if (c == '{' || c == '[') ++depth;
			if ((c == '}' || c == ']') && --depth == 0) return true;
		}
		return false;
	}

	std::string_view text_;
	std::size_t at_{0};
};

}  // namespace

std::string json_quote(std::string_view text) {
	constexpr std::string_view digits{"0123456789abcdef"};
	std::string out{"\""};
	for (const char c : text) {
		const auto octet = static_cast<unsigned char>(c);
		if (c == '"' || c == '\\') {
			out.push_back('\\');
			out.push_back(c);
		} else if (octet < 0x20 || octet == 0x7F) {
			out += "\\u00";
			out.push_back(digits[octet >> 4U]);
			out.push_back(digits[octet & 0xFU]);
		} else {
			out.push_back(octet > 0x7F ? '?' : c);
		}
	}
	out.push_back('"');
	return out;
}

std::optional<std::map<std::string, std::string>> json_scalars(std::string_view text) { return Scanner{text}.run(); }

}  // namespace wandetect

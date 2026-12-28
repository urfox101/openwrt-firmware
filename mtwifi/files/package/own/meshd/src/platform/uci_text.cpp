#include "platform/uci_text.hpp"

#include <algorithm>

namespace mesh::platform {
namespace {

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; }

bool valid_name(std::string_view name) {
	return !name.empty() &&
	       std::ranges::all_of(name, [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
}

bool valid_type(std::string_view type) {
	return !type.empty() && std::ranges::all_of(type, [](char c) { return c >= 33 && c <= 126; });
}

class Scanner {
public:
	explicit Scanner(std::string_view text) : text_{text} {}

	[[nodiscard]] bool at_end() const { return pos_ >= text_.size(); }

	// The words of the next command, which ends at a line break, ';' or '#'. False on a syntax error.
	bool command(std::vector<std::string>& words) {
		words.clear();
		while (!at_end()) {
			const char c{text_[pos_]};
			if (is_space(c)) {
				++pos_;
			} else if (c == '\n' || c == ';') {
				++pos_;
				return true;
			} else if (c == '#') {
				while (!at_end() && text_[pos_] != '\n') ++pos_;
			} else if (std::string value; word(value)) {
				words.push_back(std::move(value));
			} else {
				return false;
			}
		}
		return true;
	}

private:
	bool word(std::string& out) {
		while (!at_end()) {
			const char c{text_[pos_]};
			if (is_space(c) || c == '\n' || c == ';' || c == '#') return true;
			if (c == '\0') return false;
			++pos_;
			if (c == '\'') {
				const auto end = text_.find('\'', pos_);
				if (end == std::string_view::npos) return false;
				out.append(text_.substr(pos_, end - pos_));
				pos_ = end + 1;
			} else if (c == '"') {
				if (!double_quoted(out)) return false;
			} else if (c == '\\') {
				escaped(out);
			} else {
				out.push_back(c);
			}
		}
		return true;
	}

	bool double_quoted(std::string& out) {
		while (!at_end()) {
			const char c{text_[pos_++]};
			if (c == '"') return true;
			if (c == '\\') {
				escaped(out);
			} else {
				out.push_back(c);
			}
		}
		return false;
	}

	// A backslash before a line break joins the lines.
	void escaped(std::string& out) {
		if (at_end()) return;
		const char c{text_[pos_++]};
		if (c != '\n') out.push_back(c);
	}

	std::string_view text_;
	std::size_t pos_{0};
};

bool keyword(std::string_view word, std::string_view full) { return word == full || word == full.substr(0, 1); }

}  // namespace

const UciOption* UciSection::find(std::string_view option) const {
	const auto it = std::ranges::find(options, option, &UciOption::name);
	return it == options.end() ? nullptr : &*it;
}

std::string UciSection::get(std::string_view option, std::string_view fallback) const {
	const auto* found = find(option);
	return found == nullptr || found->values.empty() ? std::string{fallback} : found->values.back();
}

bool UciSection::flag(std::string_view option, bool fallback) const {
	const std::string value{get(option)};
	if (value == "1" || value == "on" || value == "true" || value == "yes" || value == "enabled") return true;
	if (value == "0" || value == "off" || value == "false" || value == "no" || value == "disabled") return false;
	return fallback;
}

std::vector<std::string> UciSection::list(std::string_view option) const {
	const auto* found = find(option);
	if (found == nullptr) return {};
	if (found->is_list) return found->values;
	std::vector<std::string> result;
	std::string current;
	for (const char c : found->values.empty() ? std::string{} : found->values.back()) {
		if (is_space(c) || c == '\n') {
			if (!current.empty()) result.push_back(std::move(current));
			current.clear();
		} else {
			current.push_back(c);
		}
	}
	if (!current.empty()) result.push_back(std::move(current));
	return result;
}

const UciSection* UciPackage::find(std::string_view name) const {
	const auto it = std::ranges::find(sections, name, &UciSection::name);
	return name.empty() || it == sections.end() ? nullptr : &*it;
}

std::optional<UciPackage> parse_uci(std::string_view text) {
	if (text.size() > kMaxUciText) return std::nullopt;
	UciPackage package;
	std::optional<std::size_t> current;
	Scanner scanner{text};
	std::vector<std::string> words;
	while (!scanner.at_end()) {
		if (!scanner.command(words)) return std::nullopt;
		if (words.empty()) continue;
		const std::string& verb{words[0]};
		if (keyword(verb, "package")) {
			if (words.size() != 2) return std::nullopt;
		} else if (keyword(verb, "config")) {
			if (words.size() < 2 || words.size() > 3 || !valid_type(words[1])) return std::nullopt;
			const std::string name{words.size() == 3 ? words[2] : std::string{}};
			if (!name.empty() && !valid_name(name)) return std::nullopt;
			const auto known = std::ranges::find_if(package.sections, [&](const UciSection& s) { return !name.empty() && s.name == name; });
			current = static_cast<std::size_t>(known - package.sections.begin());
			if (known == package.sections.end()) {
				package.sections.push_back({words[1], name, {}});
			} else {
				known->type = words[1];
			}
		} else if (const bool is_list{keyword(verb, "list")}; is_list || keyword(verb, "option")) {
			if (!current || words.size() != 3 || !valid_name(words[1])) return std::nullopt;
			auto& options = package.sections[*current].options;
			auto it = std::ranges::find(options, words[1], &UciOption::name);
			if (it == options.end()) it = options.insert(options.end(), UciOption{words[1], {}, is_list});
			if (!is_list) it->values.clear();
			it->is_list = is_list;
			it->values.push_back(words[2]);
		} else {
			return std::nullopt;
		}
	}
	return package;
}

std::optional<std::string> uci_quote(std::string_view value) {
	std::string result{"'"};
	for (const char c : value) {
		if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) return std::nullopt;
		if (c == '\'') {
			result += "'\\''";
		} else {
			result.push_back(c);
		}
	}
	result.push_back('\'');
	return result;
}

}  // namespace mesh::platform

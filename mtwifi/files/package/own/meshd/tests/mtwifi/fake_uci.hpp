#pragma once
// Does to a configuration what "uci batch" would do, for the commands we use.
// Values are taken apart by the parser of the module, which test_config.cpp
// checks against hand-written text.

#include <algorithm>
#include <sstream>
#include <string>

#include "wireless_config.hpp"

namespace mesh::test {

inline std::string to_text(const std::vector<mtwifi::Section>& sections) {
	std::string out;
	const auto quote = [](const std::string& value) {
		std::string text{"'"};
		for (const char c : value) text += c == '\'' ? std::string{"'\\''"} : std::string{c};
		return text + "'";
	};
	for (const auto& section : sections) {
		out += "config " + section.type + (section.id.starts_with('@') ? "" : " " + quote(section.id)) + "\n";
		for (const auto& [name, values] : section.options) {
			for (const auto& value : values) out += (values.size() > 1 ? "list " : "option ") + name + " " + quote(value) + "\n";
		}
	}
	return out;
}

// Up to this many commands, as if the program had been killed then.
inline std::string run_uci(const std::string& text, const std::string& commands, std::size_t limit = 10000) {
	auto sections = mtwifi::WirelessConfig::parse(text)->sections();
	std::istringstream lines{commands};
	std::string line;
	while (limit-- > 0 && std::getline(lines, line)) {
		const auto space = line.find(' ');
		const auto verb = line.substr(0, space);
		auto rest = line.substr(space + 1);
		if (verb == "commit") continue;
		rest.erase(0, std::string{"wireless."}.size());
		const auto equal = rest.find('=');
		const auto path = rest.substr(0, equal);
		const auto dot = path.find('.');
		const auto id = path.substr(0, dot);
		std::string value;
		if (equal != std::string::npos) {
			// Unquote with the lexer.
			value = mtwifi::WirelessConfig::parse("config x y\noption v " + rest.substr(equal + 1) + "\n")->sections()[0].get("v");
		}
		auto found = std::find_if(sections.begin(), sections.end(), [&](const auto& section) { return section.id == id; });
		if (verb == "set" && dot == std::string::npos) {
			if (found == sections.end()) sections.push_back({value, id, {}});
		} else if (found == sections.end()) {
			continue;
		} else if (verb == "set") {
			const auto name = path.substr(dot + 1);
			std::erase_if(found->options, [&](const auto& option) { return option.first == name; });
			found->options.push_back({name, {value}});
		} else if (verb == "delete" && dot == std::string::npos) {
			sections.erase(found);
		} else if (verb == "delete") {
			std::erase_if(found->options, [&](const auto& option) { return option.first == path.substr(dot + 1); });
		} else if (verb == "reorder") {
			auto section = *found;
			sections.erase(found);
			sections.insert(sections.begin() + std::stoi(value), std::move(section));
		}
	}
	return to_text(sections);
}

}  // namespace mesh::test

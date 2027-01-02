#include "text.hpp"

#include <cstdio>
#include <vector>

namespace ftpshare {

Command parse_command(std::string_view line) {
	Command command;
	const auto space = line.find(' ');
	for (const char c : line.substr(0, space)) command.verb += c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
	if (space != std::string_view::npos) command.argument = line.substr(space + 1);
	return command;
}

std::string resolve(std::string_view current, std::string_view argument) {
	const std::string whole{argument.starts_with('/') ? std::string{argument} : std::string{current} + "/" + std::string{argument}};
	std::vector<std::string_view> parts;
	std::string_view rest{whole};
	while (!rest.empty()) {
		const auto slash = rest.find('/');
		const auto part = rest.substr(0, slash);
		rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1);
		if (part.empty() || part == ".") continue;
		if (part != "..") {
			parts.push_back(part);
		} else if (!parts.empty()) {
			parts.pop_back();
		}
	}
	std::string path;
	for (const auto part : parts) path.append("/").append(part);
	return path.empty() ? "/" : path;
}

std::string list_line(const Entry& entry, std::time_t now) {
	std::tm t{};
	gmtime_r(&entry.modified, &t);
	constexpr std::time_t half_year{182 * 86400};
	char date[32];
	const bool recent{entry.modified <= now + 86400 && entry.modified > now - half_year};
	// Always English, whatever the locale says.
	constexpr const char* months[]{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	if (recent) {
		std::snprintf(date, sizeof date, "%s %2d %02d:%02d", months[t.tm_mon], t.tm_mday, t.tm_hour, t.tm_min);
	} else {
		std::snprintf(date, sizeof date, "%s %2d %5d", months[t.tm_mon], t.tm_mday, t.tm_year + 1900);
	}
	char start[96];
	std::snprintf(start, sizeof start, "%s 1 usb usb %12llu %s ", entry.directory ? "drwxr-xr-x" : "-rw-r--r--",
	              static_cast<unsigned long long>(entry.size), date);
	return start + entry.name + "\r\n";
}

std::string facts_line(const Entry& entry) {
	std::string line{entry.directory ? "type=dir;" : "type=file;size=" + std::to_string(entry.size) + ";"};
	return line + "modify=" + timestamp(entry.modified) + "; " + entry.name + "\r\n";
}

std::string timestamp(std::time_t time) {
	std::tm t{};
	gmtime_r(&time, &t);
	char text[32];
	return std::strftime(text, sizeof text, "%Y%m%d%H%M%S", &t) != 0 ? text : "19700101000000";
}

std::string quoted(std::string_view path) {
	std::string text{"\""};
	for (const char c : path) text.append(c == '"' ? 2 : 1, c);
	return text + '"';
}

bool printable(std::string_view name) {
	for (const char c : name) {
		if (static_cast<unsigned char>(c) < 32 || c == 127) return false;
	}
	return !name.empty();
}

}  // namespace ftpshare

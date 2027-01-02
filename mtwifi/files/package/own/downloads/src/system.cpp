#include "system.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <charconv>
#include <cstdio>
#include <ctime>

namespace downloads {

void Fd::reset(int fd) {
	if (fd_ >= 0) close(fd_);
	fd_ = fd;
}

std::optional<std::string> read_file(const std::string& path, std::size_t limit) {
	const Fd fd{open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)};
	if (!fd) return std::nullopt;
	std::string text;
	char part[16384];
	while (true) {
		const auto n = read(fd.get(), part, sizeof part);
		if (n < 0) return std::nullopt;
		if (n == 0) return text;
		text.append(part, static_cast<std::size_t>(n));
		if (text.size() > limit) return std::nullopt;
	}
}

bool write_file(const std::string& path, std::string_view text) {
	const std::string fresh{path + ".new"};
	{
		const Fd fd{open(fresh.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600)};
		if (!fd || write(fd.get(), text.data(), text.size()) != static_cast<ssize_t>(text.size())) return false;
	}
	return std::rename(fresh.c_str(), path.c_str()) == 0;
}

std::int64_t now_ms() {
	timespec t{};
	clock_gettime(CLOCK_MONOTONIC, &t);
	return std::int64_t{t.tv_sec} * 1000 + t.tv_nsec / 1'000'000;
}

std::string json_text(std::string_view text) {
	std::string out{"\""};
	for (std::size_t i{0}; i < text.size();) {
		const auto c = static_cast<unsigned char>(text[i]);
		if (c < 0x80) {
			if (c < 32 || c == 127) {
				char code[8];
				std::snprintf(code, sizeof code, "\\u%04x", c);
				out += code;
			} else {
				if (c == '"' || c == '\\') out += '\\';
				out += text[i];
			}
			++i;
			continue;
		}
		const std::size_t size{c >= 0xC2 && c < 0xE0 ? 2U : c >= 0xE0 && c < 0xF0 ? 3U : c >= 0xF0 && c < 0xF5 ? 4U : 0U};
		bool good{size != 0 && i + size <= text.size()};
		for (std::size_t j{1}; good && j < size; ++j) good = (static_cast<unsigned char>(text[i + j]) & 0xC0U) == 0x80U;
		out += good ? text.substr(i, size) : std::string_view{"?"};
		i += good ? size : 1;
	}
	return out + '"';
}

std::string to_text(const Progress& p) {
	auto line = [](std::string_view key, std::string value) {
		for (auto& c : value) {
			if (c == '\n') c = ' ';
		}
		return std::string{key} + " " + value + "\n";
	};
	return line("state", p.state) + line("name", p.name) + line("size", std::to_string(p.size)) + line("done", std::to_string(p.done)) +
	       line("sent", std::to_string(p.sent)) + line("peers", std::to_string(p.peers)) + line("error", p.error.substr(0, 500)) + "\n";
}

void report(int fd, const Progress& progress) {
	const auto text = to_text(progress);
	(void)!write(fd, text.data(), text.size());
}

Progress progress_from(std::string_view text) {
	Progress p;
	while (!text.empty()) {
		const auto end = text.find('\n');
		const auto line = text.substr(0, end);
		text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
		const auto space = line.find(' ');
		if (space == std::string_view::npos) continue;
		const auto key = line.substr(0, space);
		const auto value = line.substr(space + 1);
		const auto number = [&](auto& into) { std::from_chars(value.data(), value.data() + value.size(), into); };
		if (key == "state") p.state = value;
		else if (key == "name") p.name = value;
		else if (key == "error") p.error = value;
		else if (key == "size") number(p.size);
		else if (key == "done") number(p.done);
		else if (key == "sent") number(p.sent);
		else if (key == "peers") number(p.peers);
	}
	return p;
}

}  // namespace downloads

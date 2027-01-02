#include "torrent.hpp"

#include <algorithm>

#include "bencode.hpp"

namespace downloads {
namespace {

constexpr std::size_t kFiles{20'000};

int hex(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	c = static_cast<char>(c | 32);
	return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

std::span<const std::uint8_t> bytes(std::string_view text) { return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}; }

// 40 hexadecimal digits or 32 of base 32
std::optional<Digest> parse_hash(std::string_view text) {
	Digest digest{};
	if (text.size() == 40) {
		for (std::size_t i{0}; i < 20; ++i) {
			const int high{hex(text[2 * i])};
			const int low{hex(text[2 * i + 1])};
			if (high < 0 || low < 0) return std::nullopt;
			digest[i] = static_cast<std::uint8_t>(high * 16 + low);
		}
		return digest;
	}
	if (text.size() != 32) return std::nullopt;
	std::uint32_t bits{0};
	unsigned count{0};
	std::size_t at{0};
	for (const char c : text) {
		const char l{static_cast<char>(c | 32)};
		unsigned value{};
		if (l >= 'a' && l <= 'z') value = static_cast<unsigned>(l - 'a');
		else if (c >= '2' && c <= '7') value = static_cast<unsigned>(c - '2') + 26;
		else return std::nullopt;
		bits = (bits << 5U) | value;
		count += 5;
		if (count >= 8) {
			count -= 8;
			digest[at++] = static_cast<std::uint8_t>(bits >> count);
		}
	}
	return digest;
}

bool usable_tracker(std::string_view url) { return url.size() < 2000 && (url.starts_with("http://") || url.starts_with("https://") || url.starts_with("udp://")); }

void add_tracker(Torrent& torrent, std::string_view url) {
	if (usable_tracker(url) && torrent.trackers.size() < 30 && !std::ranges::contains(torrent.trackers, url)) torrent.trackers.emplace_back(url);
}

}  // namespace

std::string percent_decode(std::string_view text) {
	std::string out;
	for (std::size_t i{0}; i < text.size(); ++i) {
		if (text[i] == '%' && i + 2 < text.size() && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0) {
			out += static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2]));
			i += 2;
		} else {
			out += text[i];
		}
	}
	return out;
}

std::string percent_encode(std::span<const std::uint8_t> data) {
	constexpr std::string_view digits{"0123456789ABCDEF"};
	std::string out;
	for (const auto b : data) {
		out += '%';
		out += digits[b >> 4U];
		out += digits[b & 15U];
	}
	return out;
}

std::string safe_name(std::string_view text) {
	std::string name;
	for (const char c : text) name += static_cast<unsigned char>(c) < 32 || c == 127 || std::string_view{"/\\:*?\"<>|"}.contains(c) ? '_' : c;
	// 255 bytes are the limit; not in the middle of a character, and the end of the name says what it is
	if (name.size() > 200) {
		const auto dot = name.rfind('.');
		const std::string end{dot != std::string::npos && name.size() - dot <= 10 ? name.substr(dot) : ""};
		std::size_t cut{200 - end.size()};
		while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0U) == 0x80U) --cut;
		name = name.substr(0, cut) + end;
	}
	while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
	while (!name.empty() && (name.front() == '.' || name.front() == ' ')) name.erase(0, 1);
	return name.empty() ? "download" : name;
}

std::optional<Info> parse_info(std::string_view text) {
	std::size_t used{0};
	const auto value = decode(text, &used);
	if (!value || used != text.size() || value->kind != Value::Kind::dictionary) return std::nullopt;
	Info info;
	const auto name = value->text_of("name.utf-8").empty() ? value->text_of("name") : value->text_of("name.utf-8");
	info.name = safe_name(name);
	info.closed = value->number_of("private").value_or(0) == 1;
	const auto piece = value->number_of("piece length").value_or(0);
	const auto pieces = value->text_of("pieces");
	if (piece < 1024 || piece > 64 * 1024 * 1024 || pieces.empty() || pieces.size() % 20 != 0) return std::nullopt;
	info.piece_size = static_cast<std::uint32_t>(piece);

	constexpr std::int64_t limit{std::int64_t{1} << 46};
	if (const auto* files = value->find("files", Value::Kind::list)) {
		if (files->list.empty() || files->list.size() > kFiles) return std::nullopt;
		for (const auto& file : files->list) {
			const auto size = file.number_of("length");
			const auto* path = file.find("path.utf-8", Value::Kind::list);
			if (path == nullptr) path = file.find("path", Value::Kind::list);
			if (!size || *size < 0 || *size > limit || path == nullptr || path->list.empty() || path->list.size() > 20) return std::nullopt;
			std::string full{info.name};
			for (const auto& part : path->list) full += "/" + safe_name(part.text);
			info.files.push_back({full, static_cast<std::uint64_t>(*size)});
			info.size += static_cast<std::uint64_t>(*size);
			if (info.size > static_cast<std::uint64_t>(limit)) return std::nullopt;
		}
		// Two names that became the same one would overwrite each other.
		std::vector<std::string_view> paths;
		for (const auto& file : info.files) paths.push_back(file.path);
		std::ranges::sort(paths);
		if (std::ranges::adjacent_find(paths) != paths.end()) return std::nullopt;
	} else {
		const auto size = value->number_of("length");
		if (!size || *size <= 0 || *size > limit) return std::nullopt;
		info.size = static_cast<std::uint64_t>(*size);
		info.files.push_back({info.name, info.size});
	}
	if (pieces.size() / 20 != (info.size + info.piece_size - 1) / info.piece_size) return std::nullopt;
	for (std::size_t i{0}; i < pieces.size(); i += 20) {
		Digest digest{};
		std::ranges::copy(bytes(pieces.substr(i, 20)), digest.begin());
		info.pieces.push_back(digest);
	}
	return info;
}

std::optional<Torrent> parse_torrent(std::string_view text) {
	const auto value = decode(text);
	if (!value) return std::nullopt;
	const auto* info = value->find("info", Value::Kind::dictionary);
	if (info == nullptr) return std::nullopt;
	Torrent torrent;
	torrent.info = parse_info(info->raw);
	if (!torrent.info) return std::nullopt;
	torrent.hash = sha1(bytes(info->raw));
	torrent.name = torrent.info->name;
	add_tracker(torrent, value->text_of("announce"));
	if (const auto* tiers = value->find("announce-list", Value::Kind::list)) {
		for (const auto& tier : tiers->list) {
			for (const auto& url : tier.list) add_tracker(torrent, url.text);
		}
	}
	return torrent;
}

std::optional<Torrent> parse_magnet(std::string_view link) {
	if (!link.starts_with("magnet:?")) return std::nullopt;
	Torrent torrent;
	bool found{false};
	auto rest = link.substr(8);
	while (!rest.empty()) {
		const auto end = rest.find('&');
		const auto pair = rest.substr(0, end);
		rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
		const auto equals = pair.find('=');
		if (equals == std::string_view::npos) continue;
		const auto key = pair.substr(0, equals);
		auto value = percent_decode(pair.substr(equals + 1));
		if (key == "xt" && value.starts_with("urn:btih:")) {
			const auto hash = parse_hash(std::string_view{value}.substr(9));
			if (!hash) return std::nullopt;
			torrent.hash = *hash;
			found = true;
		} else if (key == "dn") {
			std::ranges::replace(value, '+', ' ');
			torrent.name = safe_name(value);
		} else if (key == "tr" || key.starts_with("tr.")) {
			add_tracker(torrent, value);
		}
	}
	if (!found) return std::nullopt;
	if (torrent.name.empty()) torrent.name = "magnet";
	return torrent;
}

}  // namespace downloads

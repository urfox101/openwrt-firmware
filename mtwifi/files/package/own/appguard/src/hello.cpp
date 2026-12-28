#include "hello.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string_view>
#include <vector>

namespace appguard {
namespace {

// Reads numbers in network order. After the end everything is 0 and ok() is false.
class Reader {
public:
	explicit Reader(Bytes data) : data_(data) {}

	bool ok() const { return ok_; }
	std::size_t left() const { return data_.size(); }

	Bytes take(std::size_t n) {
		if (n > data_.size()) {
			ok_ = false;
			data_ = {};
			return {};
		}
		const Bytes part = data_.first(n);
		data_ = data_.subspan(n);
		return part;
	}

	std::uint32_t number(std::size_t bytes) {
		std::uint32_t v = 0;
		for (const std::uint8_t b : take(bytes))
			v = v << 8 | b;
		return v;
	}

	// As much as there is; the end of a hello may still be on its way.
	Bytes take_some(std::size_t n) { return take(std::min(n, data_.size())); }

private:
	Bytes data_;
	bool ok_ = true;
};

// Names go into a comparison and never further, but only plain ones make sense.
Target named(std::string_view raw) {
	if (raw.ends_with('.'))
		raw.remove_suffix(1);
	if (raw.empty() || raw.size() > 253)
		return {};
	std::string name;
	name.reserve(raw.size());
	for (const char c : raw) {
		const auto u = static_cast<unsigned char>(c);
		if (!std::isalnum(u) && c != '.' && c != '-' && c != '_')
			return {};
		name.push_back(static_cast<char>(std::tolower(u)));
	}
	return {Status::found, std::move(name)};
}

std::string_view text(Bytes b) {
	return {reinterpret_cast<const char *>(b.data()), b.size()};
}

Target read_tls(Bytes data) {
	// A hello can be spread over several records.
	std::vector<std::uint8_t> hello;
	Reader records(data);
	while (records.left() > 0) {
		if (records.number(1) != 22)
			return {};
		records.number(2);
		const std::size_t size = records.number(2);
		if (!records.ok())
			break;
		const Bytes part = records.take_some(size);
		hello.insert(hello.end(), part.begin(), part.end());
	}

	const Target more{Status::need_more, {}};
	Reader r{Bytes(hello)};
	const std::uint32_t type = r.number(1);
	if (!r.ok())
		return more;
	if (type != 1)
		return {};
	const std::size_t total = r.number(3);
	if (!r.ok())
		return more;
	const bool complete = r.left() >= total;
	Reader body(r.take_some(total));
	body.take(2 + 32);
	body.take(body.number(1)); // session
	body.take(body.number(2)); // ciphers
	body.take(body.number(1)); // compression
	std::size_t extensions = body.number(2);
	while (body.ok() && extensions >= 4) {
		const std::uint32_t kind = body.number(2);
		const std::size_t size = body.number(2);
		const Bytes content = body.take(size);
		if (!body.ok() || size + 4 > extensions)
			break;
		extensions -= size + 4;
		if (kind != 0)
			continue;
		Reader list(content);
		list.number(2);
		while (list.ok() && list.left() > 0) {
			const std::uint32_t name_type = list.number(1);
			const Bytes name = list.take(list.number(2));
			if (list.ok() && name_type == 0)
				return named(text(name));
		}
		return {};
	}
	return complete ? Target{} : more;
}

constexpr std::array<std::string_view, 8> methods{"GET ", "POST ", "HEAD ", "PUT ", "OPTIONS ", "DELETE ", "PATCH ", "CONNECT "};

bool same(std::string_view a, std::string_view lower) {
	return a.size() == lower.size() && std::equal(a.begin(), a.end(), lower.begin(), [](char x, char y) {
		return std::tolower(static_cast<unsigned char>(x)) == y;
	});
}

Target read_http(std::string_view s) {
	const std::size_t end = s.find("\r\n\r\n");
	const std::string_view head = s.substr(0, end);
	std::size_t at = head.find("\r\n");
	while (at != std::string_view::npos) {
		at += 2;
		const std::size_t next = head.find("\r\n", at);
		if (next == std::string_view::npos && end == std::string_view::npos)
			break; // this line is not finished
		std::string_view line = head.substr(at, next == std::string_view::npos ? next : next - at);
		if (line.size() > 5 && same(line.substr(0, 5), "host:")) {
			line.remove_prefix(5);
			while (!line.empty() && (line.front() == ' ' || line.front() == '\t'))
				line.remove_prefix(1);
			while (!line.empty() && (line.back() == ' ' || line.back() == '\t'))
				line.remove_suffix(1);
			return named(line.substr(0, line.find(':')));
		}
		at = next;
	}
	return {end == std::string_view::npos ? Status::need_more : Status::unknown, {}};
}

} // namespace

Target read_target(Bytes data) {
	if (data.empty())
		return {Status::need_more, {}};
	if (data[0] == 22)
		return read_tls(data);
	const std::string_view s = text(data);
	for (const std::string_view m : methods) {
		if (s.starts_with(m))
			return read_http(s);
		if (m.starts_with(s))
			return {Status::need_more, {}};
	}
	return {};
}

std::optional<Segment> read_segment(Bytes packet) {
	if (packet.empty())
		return std::nullopt;
	const unsigned version = packet[0] >> 4;
	Segment s;
	Bytes tcp;
	if (version == 4) {
		if (packet.size() < 20)
			return std::nullopt;
		const std::size_t head = (packet[0] & 15u) * 4u;
		const std::size_t total = static_cast<std::size_t>(packet[2] << 8 | packet[3]);
		const unsigned fragment = (packet[6] & 0x3fu) << 8 | packet[7];
		if (head < 20 || total < head || total > packet.size() || packet[9] != 6 || fragment != 0)
			return std::nullopt;
		s.flow.assign(text(packet.subspan(12, 8)));
		tcp = packet.subspan(head, total - head);
	} else if (version == 6) {
		if (packet.size() < 40)
			return std::nullopt;
		const std::size_t size = static_cast<std::size_t>(packet[4] << 8 | packet[5]);
		// TCP behind extension headers is not worth the effort.
		if (packet[6] != 6 || size + 40 > packet.size())
			return std::nullopt;
		s.flow.assign(text(packet.subspan(8, 32)));
		tcp = packet.subspan(40, size);
	} else {
		return std::nullopt;
	}
	if (tcp.size() < 20)
		return std::nullopt;
	const std::size_t offset = (tcp[12] >> 4) * 4u;
	if (offset < 20 || offset > tcp.size())
		return std::nullopt;
	s.flow.append(text(tcp.first(4)));
	Reader seq(tcp.subspan(4, 4));
	s.seq = seq.number(4);
	s.syn = (tcp[13] & 2) != 0;
	s.payload = tcp.subspan(offset);
	return s;
}

} // namespace appguard

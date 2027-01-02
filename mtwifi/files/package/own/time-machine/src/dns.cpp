#include "dns.hpp"

#include <algorithm>

namespace timemachine {
namespace {

void put16(Bytes& out, std::uint16_t value) {
	out.push_back(static_cast<std::uint8_t>(value >> 8U));
	out.push_back(static_cast<std::uint8_t>(value & 255U));
}

void put32(Bytes& out, std::uint32_t value) {
	put16(out, static_cast<std::uint16_t>(value >> 16U));
	put16(out, static_cast<std::uint16_t>(value & 0xFFFFU));
}

void append(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }

class Reader {
public:
	explicit Reader(std::span<const std::uint8_t> packet) : packet_{packet} {}

	std::optional<std::uint16_t> u16() {
		if (packet_.size() - at_ < 2) return std::nullopt;
		const auto value = static_cast<std::uint16_t>(packet_[at_] << 8U | packet_[at_ + 1]);
		at_ += 2;
		return value;
	}

	std::optional<Name> name() {
		Name name;
		std::size_t at{at_};
		std::size_t length{0};
		bool jumped{false};
		// Pointers may only lead back, so this comes to an end.
		while (at < packet_.size()) {
			const std::size_t size{packet_[at]};
			if (size == 0) {
				if (!jumped) at_ = at + 1;
				return name;
			}
			if ((size & 0xC0U) == 0xC0U) {
				if (at + 1 >= packet_.size()) return std::nullopt;
				const std::size_t target{(size & 0x3FU) << 8U | packet_[at + 1]};
				if (target >= at) return std::nullopt;
				if (!jumped) at_ = at + 2;
				jumped = true;
				at = target;
				continue;
			}
			length += size + 1;
			if (size > 63 || length > 255 || at + 1 + size > packet_.size()) return std::nullopt;
			name.emplace_back(reinterpret_cast<const char*>(&packet_[at + 1]), size);
			at += size + 1;
		}
		return std::nullopt;
	}

private:
	std::span<const std::uint8_t> packet_;
	std::size_t at_{0};
};

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

}  // namespace

std::optional<Query> parse_query(std::span<const std::uint8_t> packet) {
	Reader in{packet};
	std::array<std::uint16_t, 6> header{};
	for (auto& field : header) {
		const auto value = in.u16();
		if (!value) return std::nullopt;
		field = *value;
	}
	// An answer, or something other than a plain question
	if ((header[1] & 0xF800U) != 0) return std::nullopt;
	Query query{header[0], {}};
	for (unsigned i{0}; i < header[2]; ++i) {
		auto name = in.name();
		const auto type = in.u16();
		const auto cls = in.u16();
		if (!name || !type || !cls) return std::nullopt;
		const unsigned kind{*cls & 0x7FFFU};
		if (kind == 1 || kind == kAny) query.questions.push_back({std::move(*name), *type, (*cls & 0x8000U) != 0});
	}
	return query;
}

bool same_name(const Name& a, const Name& b) {
	return std::ranges::equal(a, b, [](const std::string& x, const std::string& y) { return std::ranges::equal(x, y, {}, lower, lower); });
}

bool matches(const Question& question, const Record& record) {
	return (question.type == record.type || question.type == kAny) && same_name(question.name, record.name);
}

Bytes name_data(const Name& name) {
	Bytes out;
	for (const auto& part : name) {
		const auto size = std::min<std::size_t>(part.size(), 63);
		out.push_back(static_cast<std::uint8_t>(size));
		out.insert(out.end(), part.begin(), part.begin() + static_cast<std::ptrdiff_t>(size));
	}
	out.push_back(0);
	return out;
}

Bytes srv_data(std::uint16_t port, const Name& host) {
	Bytes out;
	put32(out, 0);  // priority and weight
	put16(out, port);
	append(out, name_data(host));
	return out;
}

Bytes txt_data(std::span<const std::string> texts) {
	Bytes out;
	for (const auto& text : texts) {
		const auto size = std::min<std::size_t>(text.size(), 255);
		out.push_back(static_cast<std::uint8_t>(size));
		out.insert(out.end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>(size));
	}
	if (out.empty()) out.push_back(0);
	return out;
}

Bytes build_answer(std::span<const Record> records, std::uint16_t id, const Question* legacy) {
	Bytes out;
	put16(out, id);
	put16(out, 0x8400);  // an answer of the one who knows
	put16(out, legacy != nullptr ? 1 : 0);
	put16(out, static_cast<std::uint16_t>(records.size()));
	put32(out, 0);
	if (legacy != nullptr) {
		append(out, name_data(legacy->name));
		put16(out, legacy->type);
		put16(out, 1);
	}
	for (const auto& record : records) {
		append(out, name_data(record.name));
		put16(out, record.type);
		put16(out, record.unique && legacy == nullptr ? 0x8001 : 1);
		put32(out, legacy != nullptr ? std::min<std::uint32_t>(record.ttl, 10) : record.ttl);
		put16(out, static_cast<std::uint16_t>(record.data.size()));
		append(out, record.data);
	}
	return out;
}

std::vector<Record> records_of(const Service& service, std::span<const Ipv4> addresses) {
	constexpr std::uint32_t kLong{4500};
	const Name host{service.host, "local"};
	const auto instance = [&](const char* type) { return Name{service.host, type, "_tcp", "local"}; };
	std::vector<Record> records;
	const auto add = [&](const char* type, std::uint16_t port, std::vector<std::string> texts) {
		const Name kind{type, "_tcp", "local"};
		records.push_back({{"_services", "_dns-sd", "_udp", "local"}, kPtr, false, kLong, name_data(kind)});
		records.push_back({kind, kPtr, false, kLong, name_data(instance(type))});
		records.push_back({instance(type), kSrv, true, 120, srv_data(port, host)});
		records.push_back({instance(type), kTxt, true, kLong, txt_data(texts)});
	};
	add("_smb", 445, {});
	// 0x82: a disk for Time Machine, over SMB
	add("_adisk", 9, {"sys=waMa=0,adVF=0x100", "dk0=adVN=" + service.share + ",adVF=0x82"});
	// Only for the picture in the Finder
	records.push_back({instance("_device-info"), kTxt, true, kLong, txt_data(std::array{std::string{"model=TimeCapsule8,119"}})});
	for (const auto& address : addresses) records.push_back({host, kA, true, 120, Bytes(address.begin(), address.end())});
	return records;
}

}  // namespace timemachine

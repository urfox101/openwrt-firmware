#include "wire.hpp"

#include <algorithm>

#include "bencode.hpp"

namespace downloads::wire {
namespace {

constexpr std::string_view kProtocol{"\x13" "BitTorrent protocol"};

void put32(std::string& out, std::uint32_t value) {
	for (unsigned shift{32}; shift > 0;) out += static_cast<char>(value >> (shift -= 8) & 255U);
}

std::string_view view(std::span<const std::uint8_t> data) { return {reinterpret_cast<const char*>(data.data()), data.size()}; }

}  // namespace

std::uint32_t get32(std::string_view text, std::size_t at) {
	std::uint32_t value{0};
	for (std::size_t i{0}; i < 4; ++i) value = value << 8U | static_cast<std::uint8_t>(text[at + i]);
	return value;
}

std::string handshake(const Digest& hash, const std::array<std::uint8_t, 20>& id) {
	std::string out{kProtocol};
	out.append(5, '\0').append(1, '\x10').append(2, '\0');
	out += view(hash);
	out += view(id);
	return out;
}

std::optional<Hello> parse_handshake(std::string_view text) {
	if (text.size() < kHandshake || !text.starts_with(kProtocol)) return std::nullopt;
	Hello hello;
	hello.extended = (static_cast<std::uint8_t>(text[25]) & 0x10U) != 0;
	std::copy_n(text.begin() + 28, 20, hello.hash.begin());
	std::copy_n(text.begin() + 48, 20, hello.id.begin());
	return hello;
}

std::string message(Id id, std::string_view body) {
	std::string out;
	put32(out, static_cast<std::uint32_t>(body.size() + 1));
	out += static_cast<char>(id);
	return out.append(body);
}

std::string have(std::uint32_t piece) {
	std::string body;
	put32(body, piece);
	return message(kHave, body);
}

std::string request(Id id, const Block& block) {
	std::string body;
	put32(body, block.piece);
	put32(body, block.offset);
	put32(body, block.length);
	return message(id, body);
}

std::optional<Block> parse_request(std::string_view body) {
	if (body.size() != 12) return std::nullopt;
	return Block{get32(body, 0), get32(body, 4), get32(body, 8)};
}

std::string extended_handshake(bool peers) {
	std::string body{'\0'};
	body += "d1:md11:ut_metadata" + encode(std::int64_t{kOurMetadata});
	if (peers) body += "6:ut_pex" + encode(std::int64_t{kOurPeers});
	return message(kExtended, body + "e1:v13:downloads 0.1e");
}

std::optional<Extensions> parse_extensions(std::string_view body) {
	const auto value = decode(body);
	if (!value || value->kind != Value::Kind::dictionary) return std::nullopt;
	Extensions result;
	if (const auto* names = value->find("m", Value::Kind::dictionary)) result.metadata = static_cast<std::uint8_t>(names->number_of("ut_metadata").value_or(0));
	const auto size = value->number_of("metadata_size").value_or(0);
	if (size > 0 && size <= 8 * 1024 * 1024) result.metadata_size = static_cast<std::uint32_t>(size);
	return result;
}

std::string metadata_message(std::uint8_t id, int type, std::uint32_t piece) {
	return message(kExtended, std::string(1, static_cast<char>(id)) + "d8:msg_type" + encode(std::int64_t{type}) + "5:piece" + encode(std::int64_t{piece}) + "e");
}

std::optional<MetadataPart> parse_metadata(std::string_view body) {
	std::size_t used{0};
	const auto value = decode(body, &used);
	if (!value) return std::nullopt;
	return MetadataPart{value->number_of("msg_type").value_or(-1), value->number_of("piece").value_or(-1), body.substr(used)};
}

std::vector<Address> compact_addresses(std::string_view text) {
	std::vector<Address> result;
	for (std::size_t i{0}; i + 6 <= text.size(); i += 6) {
		Address address;
		std::copy_n(text.begin() + static_cast<std::ptrdiff_t>(i), 4, address.ip.begin());
		address.port = static_cast<std::uint16_t>(static_cast<std::uint8_t>(text[i + 4]) << 8U | static_cast<std::uint8_t>(text[i + 5]));
		result.push_back(address);
	}
	return result;
}

std::vector<Address> parse_peers(std::string_view body) {
	const auto value = decode(body);
	return value ? compact_addresses(value->text_of("added")) : std::vector<Address>{};
}

}  // namespace downloads::wire

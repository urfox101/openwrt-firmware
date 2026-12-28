#include "settings.hpp"

#include <algorithm>
#include <string_view>

namespace mesh::wsc::detail {
namespace {

constexpr std::array<std::uint8_t, 3> wfa_vendor_id{0x00, 0x37, 0x2A};
constexpr std::uint8_t multi_ap_subelement{0x06};
constexpr std::uint8_t role_backhaul{0x40};
constexpr std::uint8_t role_fronthaul{0x20};
constexpr std::uint8_t role_teardown{0x10};

constexpr std::size_t tag_attribute_size{header_size + tag_size};

ByteView octets(std::string_view text) { return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}; }

std::uint16_t auth_type(Security security) {
	switch (security) {
		case Security::wpa3:
			return auth_sae;
		case Security::wpa2_wpa3:
			return auth_wpa2 | auth_sae;
		case Security::wpa2:
			break;
	}
	return auth_wpa2;
}

std::optional<Security> security_of(std::optional<std::uint16_t> auth) {
	if (auth == auth_wpa2) return Security::wpa2;
	if (auth == auth_sae) return Security::wpa3;
	if (auth == (auth_wpa2 | auth_sae)) return Security::wpa2_wpa3;
	return std::nullopt;
}

void put_role(SecretBytes& settings, std::uint8_t role) {
	put(settings, Attribute::vendor_extension, std::array<std::uint8_t, 6>{wfa_vendor_id[0], wfa_vendor_id[1], wfa_vendor_id[2], multi_ap_subelement, 1, role});
}

// Adds the Multi-AP bits of one vendor extension to role.
bool read_role(ByteView extension, std::uint8_t& role) {
	Reader reader{extension};
	if (!std::ranges::equal(reader.bytes(wfa_vendor_id.size()), wfa_vendor_id)) return true;  // another vendor
	while (reader.remaining() != 0) {
		const auto id = reader.u8();
		const auto value = reader.bytes(reader.u8());
		if (!reader.ok()) return false;
		if (id != multi_ap_subelement) continue;
		if (value.empty()) return false;
		role = static_cast<std::uint8_t>(role | value[0]);
	}
	return true;
}

// Returns the octets before the tag attribute that ends the data, nothing when there is none or the tag is wrong.
std::optional<ByteView> check_trailing_tag(const SessionKeys& keys, Attribute id, ByteView prefix, ByteView data) {
	if (data.size() < tag_attribute_size) return std::nullopt;
	const auto covered = data.first(data.size() - tag_attribute_size);
	Reader reader{data.last(tag_attribute_size)};
	if (reader.u16() != static_cast<std::uint16_t>(id) || reader.u16() != tag_size) return std::nullopt;
	const auto expected = make_tag(keys, {prefix, covered});
	if (!expected || !equal_constant_time(*expected, reader.rest())) return std::nullopt;
	return covered;
}

}  // namespace

bool valid_ssid(ByteView ssid) { return !ssid.empty() && ssid.size() <= 32; }

bool valid_key(ByteView key) {
	const auto hexadecimal = [](std::uint8_t c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); };
	const auto control = [](std::uint8_t c) { return c < 0x20 || c == 0x7F; };
	if (key.size() == 64) return std::ranges::all_of(key, hexadecimal);
	return key.size() >= 8 && key.size() < 64 && std::ranges::none_of(key, control);
}

void put_network(SecretBytes& settings, const BssConfig& network, Security security, const MacAddr& mac) {
	put(settings, Attribute::ssid, octets(network.ssid));
	put_u16(settings, Attribute::auth_type, auth_type(security));
	put_u16(settings, Attribute::encryption_type, encryption_aes);
	put(settings, Attribute::network_key, octets(network.key));
	put(settings, Attribute::mac_address, mac.octets);
	put_role(settings, static_cast<std::uint8_t>((network.fronthaul ? role_fronthaul : 0) | (network.backhaul ? role_backhaul : 0)));
}

void put_teardown(SecretBytes& settings, const MacAddr& mac) {
	// The receiver only looks at the teardown bit; the rest is there for strict parsers.
	put(settings, Attribute::ssid, {});
	put_u16(settings, Attribute::auth_type, auth_wpa2);
	put_u16(settings, Attribute::encryption_type, encryption_aes);
	put(settings, Attribute::network_key, {});
	put(settings, Attribute::mac_address, mac.octets);
	put_role(settings, role_teardown);
}

std::optional<Bytes> seal_settings(const SessionKeys& keys, SecretBytes& settings, const Block& iv) {
	const auto tag = make_tag(keys, {settings.view()});
	if (!tag) return std::nullopt;
	put(settings, Attribute::key_wrap_authenticator, *tag);
	const auto padding = static_cast<std::uint8_t>(block_size - settings.size() % block_size);
	settings.append(Bytes(padding, padding));
	if (!encrypt(keys, iv, settings.span())) return std::nullopt;
	Writer sealed;
	sealed.bytes(iv).bytes(settings.view());
	return sealed.take();
}

std::optional<Enrollee::Settings> open_settings(const SessionKeys& keys, ByteView sealed) {
	if (sealed.size() < 2 * block_size || sealed.size() % block_size != 0) return std::nullopt;
	Block iv{};
	std::ranges::copy(sealed.first(block_size), iv.begin());
	SecretBytes plain;
	plain.append(sealed.subspan(block_size));
	if (!decrypt(keys, iv, plain.span())) return std::nullopt;

	const std::size_t padding{plain.view().back()};
	if (padding == 0 || padding > block_size) return std::nullopt;
	if (!std::ranges::all_of(plain.view().last(padding), [padding](std::uint8_t octet) { return octet == padding; })) return std::nullopt;
	const auto settings = check_trailing_tag(keys, Attribute::key_wrap_authenticator, {}, plain.view().first(plain.size() - padding));
	if (!settings) return std::nullopt;

	Field ssid;
	Field auth;
	Field encryption;
	Field key;
	std::uint8_t role{0};
	const bool parsed = for_each_attribute(*settings, [&](Attribute id, ByteView value) {
		switch (id) {
			case Attribute::ssid:
				return ssid.set(value);
			case Attribute::auth_type:
				return auth.set(value);
			case Attribute::encryption_type:
				return encryption.set(value);
			case Attribute::network_key:
				return key.set(value);
			case Attribute::vendor_extension:
				return read_role(value, role);
			default:
				return true;
		}
	});
	if (!parsed) return std::nullopt;

	std::optional<Enrollee::Settings> result{std::in_place};
	if ((role & role_teardown) != 0) {
		result->teardown = true;
		return result;
	}
	const auto security = security_of(auth.u16());
	if (!security || encryption.u16() != encryption_aes || !valid_ssid(ssid.value()) || !valid_key(key.value())) return std::nullopt;
	result->bss.ssid.assign(ssid.value().begin(), ssid.value().end());
	result->bss.security = *security;
	result->bss.key.assign(key.value().begin(), key.value().end());
	result->bss.fronthaul = (role & role_fronthaul) != 0;
	result->bss.backhaul = (role & role_backhaul) != 0;
	return result;
}

bool append_authenticator(const SessionKeys& keys, ByteView m1, Writer& m2) {
	const auto tag = make_tag(keys, {m1, m2.data()});
	if (tag) put(m2, Attribute::authenticator, *tag);
	return tag.has_value();
}

bool verify_authenticator(const SessionKeys& keys, ByteView m1, ByteView m2) { return check_trailing_tag(keys, Attribute::authenticator, m1, m2).has_value(); }

}  // namespace mesh::wsc::detail

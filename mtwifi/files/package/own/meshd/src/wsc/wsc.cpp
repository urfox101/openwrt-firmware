#include "mesh/wsc.hpp"

#include <algorithm>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "settings.hpp"

namespace mesh::wsc {
namespace {

using namespace detail;

constexpr std::uint8_t message_m1{0x04};
constexpr std::uint8_t message_m2{0x05};
constexpr std::uint8_t band_2ghz{0x01};
constexpr std::uint8_t band_5ghz{0x02};

// Longest texts the attributes allow.
constexpr std::size_t manufacturer_limit{64};
constexpr std::size_t name_limit{32};

void put_u8(Writer& out, Attribute id, std::uint8_t value) { put(out, id, std::array<std::uint8_t, 1>{value}); }

void put_text(Writer& out, Attribute id, std::string_view text, std::size_t limit) {
	text = text.substr(0, limit);
	put_header(out, id, text.size());
	out.text(text);
}

void put_start(Writer& out, std::uint8_t message_type) {
	put_u8(out, Attribute::version, 0x10);
	put_u8(out, Attribute::message_type, message_type);
}

void put_capabilities(Writer& out, bool supports_wpa3) {
	put_u16(out, Attribute::auth_type_flags, supports_wpa3 ? auth_wpa2 | auth_sae : auth_wpa2);
	put_u16(out, Attribute::encryption_type_flags, encryption_aes);
	put_u8(out, Attribute::connection_type_flags, 0x01);       // ESS
	put_u16(out, Attribute::config_methods, 0x0480 | 0x0280);  // push button, physical and virtual
}

void put_device(Writer& out, const DeviceDescription& device, std::uint8_t rf_band) {
	put_text(out, Attribute::manufacturer, device.manufacturer, manufacturer_limit);
	put_text(out, Attribute::model_name, device.model_name, name_limit);
	put_text(out, Attribute::model_number, device.model_number, name_limit);
	put_text(out, Attribute::serial_number, device.serial, name_limit);
	put(out, Attribute::primary_device_type, std::array<std::uint8_t, 8>{0x00, 0x06, 0x00, 0x50, 0xF2, 0x04, 0x00, 0x01});
	put_text(out, Attribute::device_name, device.device_name, name_limit);
	put_u8(out, Attribute::rf_bands, rf_band);
}

void put_versions(Writer& out) {
	put(out, Attribute::os_version, std::array<std::uint8_t, 4>{0x80, 0, 0, 0});
	put(out, Attribute::vendor_extension, std::array<std::uint8_t, 6>{0x00, 0x37, 0x2A, 0x00, 0x01, 0x20});  // Version2 = 2.0
}

struct ParsedM1 {
	M1Info info;
	ByteView nonce;
	ByteView public_key;
	std::uint8_t rf_band{0};
};

std::string text(const Field& field, std::size_t limit) {
	const auto value = field.value().first(std::min(field.value().size(), limit));
	std::string out;
	out.reserve(value.size());
	for (const std::uint8_t byte : value) {
		if (byte < 0x20 || byte == 0x7F || byte == '<' || byte == '>' || byte == '&' || byte == '"' || byte == '\'') continue;
		out.push_back(static_cast<char>(byte));
	}
	return out;
}

// The views point into m1.
std::optional<ParsedM1> parse_m1(ByteView m1) {
	Field type;
	Field mac;
	Field nonce;
	Field public_key;
	Field auth_flags;
	Field rf_bands;
	Field manufacturer;
	Field model_name;
	Field device_name;
	const bool parsed = for_each_attribute(m1, [&](Attribute id, ByteView value) {
		switch (id) {
			case Attribute::message_type:
				return type.set(value);
			case Attribute::mac_address:
				return mac.set(value);
			case Attribute::enrollee_nonce:
				return nonce.set(value);
			case Attribute::public_key:
				return public_key.set(value);
			case Attribute::auth_type_flags:
				return auth_flags.set(value);
			case Attribute::rf_bands:
				return rf_bands.set(value);
			case Attribute::manufacturer:
				return manufacturer.set(value);
			case Attribute::model_name:
				return model_name.set(value);
			case Attribute::device_name:
				return device_name.set(value);
			default:
				return true;
		}
	});
	if (!parsed || !type.has_size(1) || type.value()[0] != message_m1 || !mac.has_size(6) || !nonce.has_size(nonce_size)) return std::nullopt;
	if (!rf_bands.has_size(1) || !valid_public_key(public_key.value())) return std::nullopt;

	ParsedM1 result;
	result.rf_band = rf_bands.value()[0];
	if (result.rf_band != band_2ghz && result.rf_band != band_5ghz) return std::nullopt;
	result.info.band = result.rf_band == band_2ghz ? Band::ghz2 : Band::ghz5;
	result.info.al_mac = Reader{mac.value()}.mac();
	result.info.supports_wpa3 = (auth_flags.u16().value_or(0) & auth_sae) != 0;
	result.info.manufacturer = text(manufacturer, manufacturer_limit);
	result.info.model_name = text(model_name, name_limit);
	result.info.device_name = text(device_name, name_limit);
	result.nonce = nonce.value();
	result.public_key = public_key.value();
	return result;
}

// network is null for a teardown.
std::optional<Bytes> build_one(ByteView m1, const ParsedM1& peer, const BssConfig* network, const DeviceDescription& device, const RandomSource& random) {
	Nonce nonce{};
	random(nonce);
	SecretBytes private_key{public_key_size};
	const auto public_key = generate_key_pair(random, private_key.span());
	Block iv{};
	random(iv);
	SessionKeys keys;
	if (!public_key || !derive_keys(private_key.view(), peer.public_key, peer.nonce, peer.info.al_mac, nonce, keys)) return std::nullopt;

	SecretBytes settings;
	if (network != nullptr) {
		// A network that only the uplink joins has to be described as it is: with
		// WPA2 instead, the uplink would try for ever.
		const bool as_it_is = peer.info.supports_wpa3 || !network->fronthaul;
		put_network(settings, *network, as_it_is ? network->security : Security::wpa2, peer.info.al_mac);
	} else {
		put_teardown(settings, peer.info.al_mac);
	}
	const auto sealed = seal_settings(keys, settings, iv);
	if (!sealed) return std::nullopt;

	Writer m2;
	put_start(m2, message_m2);
	put(m2, Attribute::enrollee_nonce, peer.nonce);
	put(m2, Attribute::registrar_nonce, nonce);
	put(m2, Attribute::uuid_registrar, device.uuid);
	put(m2, Attribute::public_key, *public_key);
	put_capabilities(m2, true);
	put_device(m2, device, peer.rf_band);
	put_u16(m2, Attribute::association_state, 1);
	put_u16(m2, Attribute::configuration_error, 0);
	put_u16(m2, Attribute::device_password_id, 0x0004);  // push button
	put_versions(m2);
	put(m2, Attribute::encrypted_settings, *sealed);
	if (!append_authenticator(keys, m1, m2)) return std::nullopt;
	return m2.take();
}

ByteView octets(const std::string& value) { return {reinterpret_cast<const std::uint8_t*>(value.data()), value.size()}; }

}  // namespace

Enrollee::Enrollee(const MacAddr& al_mac, Band band, bool supports_wpa3, const DeviceDescription& device, const RandomSource& random)
    : private_key_(public_key_size), mac_{al_mac} {
	random(nonce_);
	const auto public_key = generate_key_pair(random, private_key_);
	if (!public_key) {
		wipe(private_key_);
		throw std::runtime_error("WSC key generation failed");
	}
	Writer m1;
	put_start(m1, message_m1);
	put(m1, Attribute::uuid_enrollee, device.uuid);
	put(m1, Attribute::mac_address, mac_.octets);
	put(m1, Attribute::enrollee_nonce, nonce_);
	put(m1, Attribute::public_key, *public_key);
	put_capabilities(m1, supports_wpa3);
	put_u8(m1, Attribute::wps_state, 0x01);  // not configured
	put_device(m1, device, band == Band::ghz2 ? band_2ghz : band_5ghz);
	put_u16(m1, Attribute::association_state, 0);
	put_u16(m1, Attribute::device_password_id, 0x0004);  // push button
	put_u16(m1, Attribute::configuration_error, 0);
	put_versions(m1);
	m1_ = m1.take();
}

Enrollee::~Enrollee() { wipe(private_key_); }

// Moving a vector hands over its memory, so no copy of the key stays behind.
Enrollee::Enrollee(Enrollee&& other) noexcept
    : m1_{std::exchange(other.m1_, {})}, private_key_{std::exchange(other.private_key_, {})}, nonce_{other.nonce_}, mac_{other.mac_} {}

Enrollee& Enrollee::operator=(Enrollee&& other) noexcept {
	if (this != &other) {
		wipe(private_key_);
		m1_ = std::exchange(other.m1_, {});
		private_key_ = std::exchange(other.private_key_, {});
		nonce_ = other.nonce_;
		mac_ = other.mac_;
	}
	return *this;
}

std::optional<Enrollee::Settings> Enrollee::open_m2(ByteView m2) const {
	Field type;
	Field enrollee_nonce;
	Field registrar_nonce;
	Field public_key;
	Field encrypted;
	const bool parsed = for_each_attribute(m2, [&](Attribute id, ByteView value) {
		switch (id) {
			case Attribute::message_type:
				return type.set(value);
			case Attribute::enrollee_nonce:
				return enrollee_nonce.set(value);
			case Attribute::registrar_nonce:
				return registrar_nonce.set(value);
			case Attribute::public_key:
				return public_key.set(value);
			case Attribute::encrypted_settings:
				return encrypted.set(value);
			default:
				return true;
		}
	});
	if (!parsed || !type.has_size(1) || type.value()[0] != message_m2 || !registrar_nonce.has_size(nonce_size)) return std::nullopt;
	if (!std::ranges::equal(enrollee_nonce.value(), nonce_)) return std::nullopt;

	SessionKeys keys;
	if (!derive_keys(private_key_, public_key.value(), nonce_, mac_, registrar_nonce.value(), keys)) return std::nullopt;
	if (!verify_authenticator(keys, m1_, m2)) return std::nullopt;
	return open_settings(keys, encrypted.value());
}

std::optional<M1Info> inspect_m1(ByteView m1) {
	auto parsed = parse_m1(m1);
	if (!parsed) return std::nullopt;
	return std::move(parsed->info);
}

std::optional<std::vector<Bytes>> build_m2(ByteView m1, const std::vector<BssConfig>& networks, const DeviceDescription& device, const RandomSource& random) {
	const auto peer = parse_m1(m1);
	if (!peer) return std::nullopt;
	// Better no reply than one the agent rejects, or an open network by mistake.
	const auto usable = [](const BssConfig& network) { return valid_ssid(octets(network.ssid)) && valid_key(octets(network.key)); };
	if (!std::ranges::all_of(networks, usable)) return std::nullopt;

	std::vector<Bytes> messages;
	const auto add = [&](const BssConfig* network) {
		auto message = build_one(m1, *peer, network, device, random);
		if (message) messages.push_back(std::move(*message));
		return message.has_value();
	};
	if (networks.empty() && !add(nullptr)) return std::nullopt;
	for (const auto& network : networks) {
		if (!add(&network)) return std::nullopt;
	}
	return messages;
}

}  // namespace mesh::wsc

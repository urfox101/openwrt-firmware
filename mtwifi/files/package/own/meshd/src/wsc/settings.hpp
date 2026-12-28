#pragma once
// Internal to the wsc module (and its tests): attributes, the encrypted settings
// and the message authenticator.

#include <cstdint>
#include <optional>

#include "crypto.hpp"

namespace mesh::wsc::detail {

enum class Attribute : std::uint16_t {
	association_state = 0x1002,
	auth_type = 0x1003,
	auth_type_flags = 0x1004,
	authenticator = 0x1005,
	config_methods = 0x1008,
	configuration_error = 0x1009,
	connection_type_flags = 0x100D,
	encryption_type = 0x100F,
	encryption_type_flags = 0x1010,
	device_name = 0x1011,
	device_password_id = 0x1012,
	encrypted_settings = 0x1018,
	enrollee_nonce = 0x101A,
	key_wrap_authenticator = 0x101E,
	mac_address = 0x1020,
	manufacturer = 0x1021,
	message_type = 0x1022,
	model_name = 0x1023,
	model_number = 0x1024,
	network_key = 0x1027,
	os_version = 0x102D,
	public_key = 0x1032,
	registrar_nonce = 0x1039,
	rf_bands = 0x103C,
	serial_number = 0x1042,
	wps_state = 0x1044,
	ssid = 0x1045,
	uuid_enrollee = 0x1047,
	uuid_registrar = 0x1048,
	vendor_extension = 0x1049,
	version = 0x104A,
	primary_device_type = 0x1054,
};

inline constexpr std::uint16_t auth_wpa2{0x0020};
inline constexpr std::uint16_t auth_sae{0x0040};
inline constexpr std::uint16_t encryption_aes{0x0008};

inline constexpr std::size_t header_size{4};

// Works on a Writer and on SecretBytes.
template <typename Target>
void put_header(Target& target, Attribute id, std::size_t size) {
	const auto type = static_cast<std::uint16_t>(id);
	const std::array<std::uint8_t, header_size> header{static_cast<std::uint8_t>(type >> 8U), static_cast<std::uint8_t>(type),
	                                                   static_cast<std::uint8_t>(size >> 8U), static_cast<std::uint8_t>(size)};
	if constexpr (requires { target.append(header); }) {
		target.append(header);
	} else {
		target.bytes(header);
	}
}

template <typename Target>
void put(Target& target, Attribute id, ByteView value) {
	put_header(target, id, value.size());
	if constexpr (requires { target.append(value); }) {
		target.append(value);
	} else {
		target.bytes(value);
	}
}

template <typename Target>
void put_u16(Target& target, Attribute id, std::uint16_t value) {
	put(target, id, std::array<std::uint8_t, 2>{static_cast<std::uint8_t>(value >> 8U), static_cast<std::uint8_t>(value)});
}

// Calls visit(Attribute, ByteView) for each attribute until it returns false.
// False when the data is malformed or the visitor stopped.
template <typename Visitor>
[[nodiscard]] bool for_each_attribute(ByteView data, Visitor visit) {
	Reader reader{data};
	while (reader.remaining() != 0) {
		const auto id = static_cast<Attribute>(reader.u16());
		const auto value = reader.bytes(reader.u16());
		if (!reader.ok() || !visit(id, value)) return false;
	}
	return reader.ok();
}

// An attribute that may appear once.
class Field {
public:
	[[nodiscard]] bool set(ByteView value) {
		if (present_) return false;
		value_ = value;
		present_ = true;
		return true;
	}
	[[nodiscard]] bool present() const { return present_; }
	[[nodiscard]] ByteView value() const { return value_; }
	[[nodiscard]] bool has_size(std::size_t size) const { return present_ && value_.size() == size; }
	[[nodiscard]] std::optional<std::uint16_t> u16() const {
		if (!has_size(2)) return std::nullopt;
		return static_cast<std::uint16_t>(value_[0] << 8U | value_[1]);
	}

private:
	ByteView value_;
	bool present_{false};
};

// SSID of 1 to 32 octets, passphrase of 8 to 63 without control characters or 64 hexadecimal digits.
[[nodiscard]] bool valid_ssid(ByteView ssid);
[[nodiscard]] bool valid_key(ByteView key);

// Appends the settings of one network, without key wrap authenticator. The network must be valid.
void put_network(SecretBytes& settings, const BssConfig& network, Security security, const MacAddr& mac);
void put_teardown(SecretBytes& settings, const MacAddr& mac);

// Value of the Encrypted Settings attribute: adds key wrap authenticator and padding, then encrypts.
[[nodiscard]] std::optional<Bytes> seal_settings(const SessionKeys& keys, SecretBytes& settings, const Block& iv);
[[nodiscard]] std::optional<Enrollee::Settings> open_settings(const SessionKeys& keys, ByteView sealed);

// The authenticator covers the complete M1 and all of M2 before the attribute itself.
[[nodiscard]] bool append_authenticator(const SessionKeys& keys, ByteView m1, Writer& m2);
[[nodiscard]] bool verify_authenticator(const SessionKeys& keys, ByteView m1, ByteView m2);

}  // namespace mesh::wsc::detail

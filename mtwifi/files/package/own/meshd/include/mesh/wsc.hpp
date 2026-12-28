#pragma once
// Wi-Fi Simple Configuration M1/M2 as carried inside 1905. docs/protocol.md section 7.

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "mesh/bytes.hpp"
#include "mesh/types.hpp"

namespace mesh::wsc {

// Fills the buffer from a cryptographic generator; tests pass fixed octets.
using RandomSource = std::function<void(std::span<std::uint8_t>)>;
[[nodiscard]] RandomSource system_random();

struct DeviceDescription {
	std::array<std::uint8_t, 16> uuid{};
	std::string manufacturer, model_name, model_number, serial, device_name;
};

// Agent side. Holds the private key and the exact M1 until the reply is in.
class Enrollee {
public:
	Enrollee(const MacAddr& al_mac, Band band, bool supports_wpa3, const DeviceDescription& device, const RandomSource& random);
	~Enrollee();
	Enrollee(Enrollee&&) noexcept;
	Enrollee& operator=(Enrollee&&) noexcept;

	[[nodiscard]] const Bytes& m1() const { return m1_; }

	struct Settings {
		bool teardown{false};
		BssConfig bss;
	};
	// nullopt unless every check passes: message type, our nonce, public key range,
	// authenticator, padding, key wrap authenticator.
	[[nodiscard]] std::optional<Settings> open_m2(ByteView m2) const;

private:
	Bytes m1_;
	Bytes private_key_;  // wiped on destruction
	std::array<std::uint8_t, 16> nonce_{};
	MacAddr mac_;
};

struct M1Info {
	MacAddr al_mac;
	Band band{Band::ghz2};
	bool supports_wpa3{false};
	std::string manufacturer, model_name, device_name;
};
[[nodiscard]] std::optional<M1Info> inspect_m1(ByteView m1);

// Controller side: one independent M2 per network. An empty list yields a single
// teardown M2. nullopt when the M1 is unusable. Downgrades fronthaul networks to
// WPA2 when the M1 does not announce WPA3, never those with fronthaul=false.
[[nodiscard]] std::optional<std::vector<Bytes>> build_m2(ByteView m1, const std::vector<BssConfig>& networks, const DeviceDescription& device,
                                                         const RandomSource& random);

}  // namespace mesh::wsc

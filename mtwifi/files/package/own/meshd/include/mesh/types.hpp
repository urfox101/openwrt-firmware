#pragma once
// Vocabulary shared by all modules.

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "mesh/bytes.hpp"

namespace mesh {

// Time is always passed in, so tests can run hours of protocol in milliseconds.
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;

enum class Band : std::uint8_t { ghz2 = 0, ghz5 = 1 };  // values as in TLV 0x0E

enum class Security : std::uint8_t { wpa2, wpa2_wpa3, wpa3 };

enum class LogLevel : std::uint8_t { debug, info, warning, error };
// Never pass keys or passphrases to the log.
void log(LogLevel level, const std::string& message);
void set_log_sink(void (*sink)(LogLevel, const std::string&));  // nullptr: stderr

// One Wi-Fi network as handed from the controller to the agents.
struct BssConfig {
	std::string ssid;
	Security security{Security::wpa2};
	std::string key;
	bool fronthaul{true};  // for phones and computers
	bool backhaul{false};  // for other mesh units

	bool operator==(const BssConfig&) const = default;
};

// Whether it can be written to the Wi-Fi settings and handed to other units: a
// name of 1 to 32 octets without control characters, and a key of 8 to 63 printable
// ASCII characters, or of 64 hexadecimal digits with WPA2 only.
[[nodiscard]] bool usable(const BssConfig& network);

struct OperatingClass {
	std::uint8_t op_class{0};
	std::int8_t max_eirp_dbm{0};
	std::vector<std::uint8_t> non_operable;  // channels
	bool operator==(const OperatingClass&) const = default;
};

struct RadioInfo {
	MacAddr ruid;
	std::string name;  // uci name of the wifi-device
	Band band{Band::ghz2};
	std::uint8_t channel{0};
	std::uint8_t op_class{0};
	std::int8_t tx_power_dbm{0};
	std::uint8_t max_bss{1};
	std::vector<OperatingClass> classes;
	Bytes ht_caps;  // value of TLV 0x86/0x87/0x88 after the RUID, empty when unsupported
	Bytes vht_caps;
	Bytes he_caps;
};

struct BssInfo {
	MacAddr ruid;
	MacAddr bssid;
	std::string interface;  // "rax0"
	BssConfig config;       // key is left empty
};

struct StationInfo {
	MacAddr mac;
	MacAddr bssid;
	std::uint32_t connected_seconds{0};
	std::int8_t signal_dbm{0};
	std::uint32_t downlink_mbps{0};
	std::uint32_t uplink_mbps{0};
	std::uint64_t tx_bytes{0};
	std::uint64_t rx_bytes{0};
	std::uint32_t tx_packets{0};
	std::uint32_t rx_packets{0};
	bool supports_btm{false};
	bool supports_beacon{false};  // can measure other access points for us (802.11k)
	bool is_backhaul{false};  // another mesh unit, never steer it
};

// The one access point a wireless uplink may join.
struct UplinkTarget {
	MacAddr bssid;
	std::uint8_t channel{0};
	bool operator==(const UplinkTarget&) const = default;
};

// RCPI as used on the wire: 0..220 in half dB steps from -110 dBm.
[[nodiscard]] std::uint8_t dbm_to_rcpi(int dbm);
[[nodiscard]] int rcpi_to_dbm(std::uint8_t rcpi);
// Operating class (global table) for a 20 MHz channel, 0 when unknown.
[[nodiscard]] std::uint8_t op_class_20mhz(std::uint8_t channel);

}  // namespace mesh

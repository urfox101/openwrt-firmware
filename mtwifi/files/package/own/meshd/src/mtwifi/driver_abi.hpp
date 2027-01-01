#pragma once
// Numbers and memory layouts of mt_wifi 7.6.7.3 on 64-bit little-endian Linux,
// see docs/driver-interface.md. Requests are always sent zeroed and in full
// length: the driver does not check how much it was given.

#include <bit>
#include <cstddef>
#include <cstdint>

namespace mesh::mtwifi::abi {

static_assert(std::endian::native == std::endian::little);

inline constexpr unsigned long kIoctlOid{0x8BE1};
inline constexpr unsigned long kIoctlSet{0x8BE2};  // text "key=value"

// Reading uses the plain number, writing the number with this bit.
inline constexpr std::uint16_t kOidWrite{0x8000};
inline constexpr std::uint16_t kOidWapp{0x0647};
inline constexpr std::uint16_t kOidBtmResponse{0x093A};
inline constexpr std::uint16_t kOidWnm{0x094A};
inline constexpr std::uint16_t kOidRrm{0x094C};
inline constexpr std::uint16_t kOidHtCaps{0x0996};
inline constexpr std::uint16_t kOidVhtCaps{0x0997};
inline constexpr std::uint16_t kOidOperatingClasses{0x0999};
inline constexpr std::uint16_t kOidBssInfo{0x099A};
inline constexpr std::uint16_t kOidWifi6Caps{0x09AA};

inline constexpr std::uint8_t kWnmSendRawBtm{5};
inline constexpr std::uint8_t kRrmSendBeaconRequest{5};

// Only harmless questions are listed. 1 switches the uplink off in one of the
// modes and 10 sends the Wi-Fi key to every process that listens on netlink.
enum class Query : std::uint8_t { stations = 7, channel_utilization = 12, uplink = 13 };

enum class Event : std::uint8_t {
	station = 6,
	stations_end = 7,
	joined = 8,
	left = 9,
	channel_utilization = 15,
	uplink = 17,
	beacon_report = 20,
	beacon_report_end = 21,
	channel_changed = 26,
	uplink_state = 28,
};

// Role bits of a BSS.
inline constexpr std::uint8_t kRoleFronthaul{0x20};
inline constexpr std::uint8_t kRoleBackhaul{0x40};

inline constexpr std::uint8_t kStationConnected{2};
inline constexpr std::uint16_t kStationSupportsBtm{0x0080};  // in StationInfo::capabilities
inline constexpr std::uint16_t kStationSupportsBeacon{0x0100};

inline constexpr char kMapModeWanted{'3'};

#pragma pack(push, 1)

struct WappRequest {
	std::uint8_t id;
	std::uint8_t length;  // unused by the driver
	std::uint32_t ifindex;
	std::uint8_t mac[6];
	std::uint32_t value;
	std::uint8_t rest[404];
};
static_assert(sizeof(WappRequest) == 420);
static_assert(offsetof(WappRequest, ifindex) == 2 && offsetof(WappRequest, mac) == 6 && offsetof(WappRequest, value) == 12);

struct WappEvent {
	std::uint8_t length;
	std::uint8_t id;
	std::uint32_t ifindex;
	std::uint8_t data[242];
};
static_assert(sizeof(WappEvent) == 248 && offsetof(WappEvent, data) == 6);

struct Station {
	std::uint8_t mac[6];
	std::uint8_t bssid[6];
	std::uint8_t state;
	std::uint16_t seconds;
	std::uint16_t downlink_mbps;
	std::uint16_t uplink_mbps;
	std::int8_t signal_dbm;
	std::uint32_t tx_bytes;
	std::uint32_t rx_bytes;
	std::uint32_t tx_packets;
	std::uint32_t rx_packets;
	std::uint8_t unused1[27];
	std::uint16_t capabilities;
	std::uint8_t he_streams;
	std::uint8_t unused2[16];
	std::uint16_t leave_reason;
	std::uint8_t reassociated;
	std::uint8_t four_address;
	std::uint8_t unused3[9];
};
static_assert(sizeof(Station) == 95);
static_assert(offsetof(Station, state) == 12 && offsetof(Station, seconds) == 13 && offsetof(Station, signal_dbm) == 19);
static_assert(offsetof(Station, tx_bytes) == 20 && offsetof(Station, rx_packets) == 32 && offsetof(Station, capabilities) == 63);
static_assert(offsetof(Station, leave_reason) == 82 && offsetof(Station, four_address) == 85);

struct BeaconReport {
	std::uint8_t mac[6];
	std::uint8_t last;
	std::uint16_t length;
	std::uint8_t data[200];
};
static_assert(sizeof(BeaconReport) == 209 && offsetof(BeaconReport, length) == 7 && offsetof(BeaconReport, data) == 9);

struct ChannelChange {
	std::uint32_t ifindex;
	std::uint8_t channel;
	std::uint8_t op_class;
};
static_assert(sizeof(ChannelChange) == 6);

struct UplinkState {
	std::uint32_t ifindex;
	std::uint32_t connected;
	std::int8_t signal_dbm;  // never filled in
	std::int8_t peer_supports_map;
};
static_assert(sizeof(UplinkState) == 10 && offsetof(UplinkState, connected) == 4);

// Front of every 802.11v and 802.11k command.
struct CommandHeader {
	std::uint8_t id;
	std::uint32_t length;  // of what follows, has to match exactly
};
static_assert(sizeof(CommandHeader) == 5);

struct RawBtmRequest {
	std::uint32_t ifindex;
	std::uint8_t station[6];
	std::uint8_t token;
	std::uint32_t timeout_seconds;
	std::uint32_t length;  // of the frame content after the token
};
static_assert(sizeof(RawBtmRequest) == 19 && offsetof(RawBtmRequest, timeout_seconds) == 11 && offsetof(RawBtmRequest, length) == 15);
inline constexpr std::size_t kMaxBtmLength{1000};

// The driver subtracts one from mode and detail, 0 means "you choose".
struct BeaconRequest {
	std::uint8_t station[6];
	std::uint16_t repetitions;
	std::uint8_t op_class;
	std::uint8_t channel;
	std::uint16_t random_interval;
	std::uint16_t duration;
	std::uint8_t bssid[6];
	std::uint8_t mode;
	std::uint8_t ssid_length;
	std::uint8_t ssid[33];
	std::uint32_t timeout_seconds;
	std::uint8_t condition;
	std::uint8_t reference;
	std::uint8_t detail;
	std::uint8_t op_class_count;
	std::uint8_t op_classes[16];
	std::uint8_t channel_count;
	std::uint8_t channels[30];
	std::uint8_t element_count;
	std::uint8_t elements[30];
};
static_assert(sizeof(BeaconRequest) == 141);
static_assert(offsetof(BeaconRequest, bssid) == 14 && offsetof(BeaconRequest, ssid_length) == 21 && offsetof(BeaconRequest, timeout_seconds) == 55);
static_assert(offsetof(BeaconRequest, detail) == 61 && offsetof(BeaconRequest, channel_count) == 79 && offsetof(BeaconRequest, element_count) == 110);

struct BtmResponseHeader {
	std::uint32_t ifindex;
	std::uint8_t station[6];
	std::uint32_t length;
};
static_assert(sizeof(BtmResponseHeader) == 14);

struct HtCaps {
	std::uint8_t tx_streams, rx_streams, short_gi_20, short_gi_40, ht40;
};
static_assert(sizeof(HtCaps) == 5);

struct VhtCaps {
	std::uint8_t tx_mcs[2], rx_mcs[2];
	std::uint8_t tx_streams, rx_streams, short_gi_80, short_gi_160, vht160, vht8080, su_beamformer, mu_beamformer;
};
static_assert(sizeof(VhtCaps) == 12);

struct Wifi6Role {
	std::uint8_t mcs_length;
	std::uint8_t mcs[12];
	std::uint8_t tx_streams, rx_streams, he8080, he160, su_beamformer, mu_beamformer;
	std::uint8_t ul_mimo, ul_mimo_ofdma, dl_mimo_ofdma, ul_ofdma, dl_ofdma;
	std::uint8_t unused[14];
};
static_assert(sizeof(Wifi6Role) == 38 && offsetof(Wifi6Role, tx_streams) == 13 && offsetof(Wifi6Role, dl_ofdma) == 23);
struct Wifi6Caps {
	std::uint8_t count;
	Wifi6Role roles[2];  // access point, uplink
};
static_assert(sizeof(Wifi6Caps) == 77);

struct OperatingClasses {
	std::uint8_t count;
	struct {
		std::uint8_t op_class, count, channels[13];
	} classes[16];
};
static_assert(sizeof(OperatingClasses) == 241);

inline constexpr std::size_t kBssInfoSize{122};  // contains the key, wipe after use
inline constexpr std::size_t kBssInfoRole{46};

#pragma pack(pop)

}  // namespace mesh::mtwifi::abi

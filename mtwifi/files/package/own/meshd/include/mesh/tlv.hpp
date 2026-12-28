#pragma once
// TLV contents. Layouts: docs/protocol.md section 6. decode() rejects anything
// that is truncated; extra octets at the end are tolerated only where noted.

#include <optional>
#include <string>
#include <vector>

#include "mesh/bytes.hpp"
#include "mesh/types.hpp"

namespace mesh::tlv {

#define MESH_TLV(Name, Type)                                         \
	static constexpr std::uint8_t kType{Type};                       \
	[[nodiscard]] Bytes encode() const;                              \
	[[nodiscard]] static std::optional<Name> decode(ByteView value); \
	bool operator==(const Name&) const = default

struct AlMac {
	MacAddr mac;
	MESH_TLV(AlMac, 0x01);
};
struct InterfaceMac {
	MacAddr mac;
	MESH_TLV(InterfaceMac, 0x02);
};

struct LocalInterface {
	MacAddr mac;
	std::uint16_t media_type{0xFFFF};
	Bytes media_info;  // 10 octets for 802.11, else empty
	bool operator==(const LocalInterface&) const = default;
};
struct DeviceInformation {
	MacAddr al_mac;
	std::vector<LocalInterface> interfaces;
	MESH_TLV(DeviceInformation, 0x03);
};
struct BridgingCapability {
	std::vector<std::vector<MacAddr>> bridges;
	MESH_TLV(BridgingCapability, 0x04);
};
struct Non1905Neighbors {
	MacAddr local;
	std::vector<MacAddr> neighbors;
	MESH_TLV(Non1905Neighbors, 0x06);
};
struct Neighbor1905 {
	MacAddr al_mac;
	bool bridged{false};
	bool operator==(const Neighbor1905&) const = default;
};
struct Neighbors1905 {
	MacAddr local;
	std::vector<Neighbor1905> neighbors;
	MESH_TLV(Neighbors1905, 0x07);
};

struct LinkMetricQuery {
	std::optional<MacAddr> neighbor;
	std::uint8_t which{2};
	MESH_TLV(LinkMetricQuery, 0x08);
};
struct TxLink {
	MacAddr local, neighbor;
	std::uint16_t media_type{0xFFFF};
	bool bridged{false};
	std::uint32_t errors{0}, packets{0};
	std::uint16_t throughput_mbps{0}, availability_percent{100}, phy_rate_mbps{0};
	bool operator==(const TxLink&) const = default;
};
struct TxLinkMetric {
	MacAddr al_mac, neighbor_al_mac;
	std::vector<TxLink> links;
	MESH_TLV(TxLinkMetric, 0x09);
};
struct RxLink {
	MacAddr local, neighbor;
	std::uint16_t media_type{0xFFFF};
	std::uint32_t errors{0}, packets{0};
	std::uint8_t rssi_db{0xFF};
	bool operator==(const RxLink&) const = default;
};
struct RxLinkMetric {
	MacAddr al_mac, neighbor_al_mac;
	std::vector<RxLink> links;
	MESH_TLV(RxLinkMetric, 0x0A);
};
struct LinkMetricResult {
	std::uint8_t code{0};
	MESH_TLV(LinkMetricResult, 0x0C);
};

struct SearchedRole {
	std::uint8_t role{0};
	MESH_TLV(SearchedRole, 0x0D);
};
struct SearchedBand {
	std::uint8_t band{0};
	MESH_TLV(SearchedBand, 0x0E);
};
struct SupportedRole {
	std::uint8_t role{0};
	MESH_TLV(SupportedRole, 0x0F);
};
struct SupportedBand {
	std::uint8_t band{0};
	MESH_TLV(SupportedBand, 0x10);
};
struct Wsc {
	Bytes message;
	MESH_TLV(Wsc, 0x11);
};

struct SupportedService {
	bool controller{false}, agent{false};
	MESH_TLV(SupportedService, 0x80);
};
struct SearchedService {
	bool controller{true};
	MESH_TLV(SearchedService, 0x81);
};
struct RadioId {
	MacAddr ruid;
	MESH_TLV(RadioId, 0x82);
};
struct OperationalBss {
	struct Bss {
		MacAddr bssid;
		std::string ssid;
		bool operator==(const Bss&) const = default;
	};
	struct Radio {
		MacAddr ruid;
		std::vector<Bss> bss;
		bool operator==(const Radio&) const = default;
	};
	std::vector<Radio> radios;
	MESH_TLV(OperationalBss, 0x83);
};
struct AssociatedClients {
	struct Client {
		MacAddr mac;
		std::uint16_t seconds{0};
		bool operator==(const Client&) const = default;
	};
	struct Bss {
		MacAddr bssid;
		std::vector<Client> clients;
		bool operator==(const Bss&) const = default;
	};
	std::vector<Bss> bss;
	MESH_TLV(AssociatedClients, 0x84);
};
struct RadioBasicCapabilities {
	MacAddr ruid;
	std::uint8_t max_bss{1};
	std::vector<OperatingClass> classes;
	MESH_TLV(RadioBasicCapabilities, 0x85);
};
struct HtCapabilities {
	MacAddr ruid;
	Bytes caps;
	MESH_TLV(HtCapabilities, 0x86);
};  // 1 octet
struct VhtCapabilities {
	MacAddr ruid;
	Bytes caps;
	MESH_TLV(VhtCapabilities, 0x87);
};  // 6 octets
struct HeCapabilities {
	MacAddr ruid;
	Bytes caps;
	MESH_TLV(HeCapabilities, 0x88);
};
struct SteeringPolicy {
	struct Radio {
		MacAddr ruid;
		std::uint8_t policy{0}, utilization_threshold{0}, rcpi_threshold{0};
		bool operator==(const Radio&) const = default;
	};
	std::vector<MacAddr> no_local_steering, no_btm;
	std::vector<Radio> radios;
	MESH_TLV(SteeringPolicy, 0x89);
};
struct MetricReportingPolicy {
	struct Radio {
		MacAddr ruid;
		std::uint8_t rcpi_threshold{0}, rcpi_hysteresis{0}, utilization_threshold{0};
		bool traffic_stats{false}, link_metrics{false};
		bool operator==(const Radio&) const = default;
	};
	std::uint8_t interval_seconds{0};
	std::vector<Radio> radios;
	MESH_TLV(MetricReportingPolicy, 0x8A);
};
struct ChannelPreference {
	struct Entry {
		std::uint8_t op_class{0};
		std::vector<std::uint8_t> channels;
		std::uint8_t preference{0}, reason{0};
		bool operator==(const Entry&) const = default;
	};
	MacAddr ruid;
	std::vector<Entry> entries;
	MESH_TLV(ChannelPreference, 0x8B);
};
struct TransmitPowerLimit {
	MacAddr ruid;
	std::int8_t dbm{0};
	MESH_TLV(TransmitPowerLimit, 0x8D);
};
struct ChannelSelectionResponse {
	MacAddr ruid;
	std::uint8_t code{0};
	MESH_TLV(ChannelSelectionResponse, 0x8E);
};
struct OperatingChannelReport {
	struct Entry {
		std::uint8_t op_class{0}, channel{0};
		bool operator==(const Entry&) const = default;
	};
	MacAddr ruid;
	std::vector<Entry> entries;
	std::int8_t power_dbm{0};
	MESH_TLV(OperatingChannelReport, 0x8F);
};
struct ClientInfo {
	MacAddr bssid, station;
	MESH_TLV(ClientInfo, 0x90);
};
struct ClientCapability {
	bool success{false};
	Bytes frame;
	MESH_TLV(ClientCapability, 0x91);
};
struct ClientAssociationEvent {
	MacAddr station, bssid;
	bool joined{false};
	MESH_TLV(ClientAssociationEvent, 0x92);
};
struct ApMetricQuery {
	std::vector<MacAddr> bssids;
	MESH_TLV(ApMetricQuery, 0x93);
};
struct ApMetrics {
	MacAddr bssid;
	std::uint8_t channel_utilization{0};
	std::uint16_t station_count{0};
	Bytes esp;  // flags octet and 3 octets per access category; default: BE only
	MESH_TLV(ApMetrics, 0x94);
};
struct StationMac {
	MacAddr station;
	MESH_TLV(StationMac, 0x95);
};
struct StationLinkMetrics {
	struct Entry {
		MacAddr bssid;
		std::uint32_t age_ms{0}, downlink_mbps{0}, uplink_mbps{0};
		std::uint8_t uplink_rcpi{0};
		bool operator==(const Entry&) const = default;
	};
	MacAddr station;
	std::vector<Entry> entries;
	MESH_TLV(StationLinkMetrics, 0x96);
};
struct BeaconMetricsQuery {
	struct ChannelReport {
		std::uint8_t op_class{0};
		std::vector<std::uint8_t> channels;
		bool operator==(const ChannelReport&) const = default;
	};
	MacAddr station;
	std::uint8_t op_class{0}, channel{0};
	MacAddr bssid;  // all FF: any
	std::uint8_t detail{0};
	std::string ssid;
	std::vector<ChannelReport> reports;
	Bytes element_ids;
	MESH_TLV(BeaconMetricsQuery, 0x99);
};
struct BeaconMetricsResponse {
	MacAddr station;
	std::uint8_t status{0};
	std::vector<Bytes> reports;
	MESH_TLV(BeaconMetricsResponse, 0x9A);
};  // whole elements, ID 39
struct SteeringRequest {
	struct Target {
		MacAddr bssid;
		std::uint8_t op_class{0}, channel{0};
		bool operator==(const Target&) const = default;
	};
	MacAddr bssid;
	bool mandate{true}, disassociation_imminent{false}, abridged{true};
	std::uint16_t window_seconds{0}, disassociation_timer{0};
	std::vector<MacAddr> stations;
	std::vector<Target> targets;
	MESH_TLV(SteeringRequest, 0x9B);
};
struct SteeringBtmReport {
	MacAddr bssid, station;
	std::uint8_t status{0};
	std::optional<MacAddr> target;
	MESH_TLV(SteeringBtmReport, 0x9C);
};
struct AssociationControl {
	MacAddr bssid;
	bool allow{false};
	std::uint16_t seconds{0};
	std::vector<MacAddr> stations;
	MESH_TLV(AssociationControl, 0x9D);
};
struct ApCapability {
	bool unassociated_on_channel{false}, unassociated_off_channel{false}, agent_steering{false};
	MESH_TLV(ApCapability, 0xA1);
};
struct StationTrafficStats {
	MacAddr station;
	std::uint32_t tx_bytes{0}, rx_bytes{0}, tx_packets{0}, rx_packets{0}, tx_errors{0}, rx_errors{0}, retries{0};
	MESH_TLV(StationTrafficStats, 0xA2);
};
struct ErrorCode {
	std::uint8_t reason{0};
	MacAddr station;
	MESH_TLV(ErrorCode, 0xA3);
};

#undef MESH_TLV

// One Beacon Report measurement element (ID 39, type 5).
struct BeaconReport {
	std::uint8_t op_class{0}, channel{0}, rcpi{0};
	MacAddr bssid;
};
[[nodiscard]] std::optional<BeaconReport> parse_beacon_report(ByteView element);

}  // namespace mesh::tlv

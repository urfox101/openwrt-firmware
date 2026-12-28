// TLVs of Multi-AP (EasyMesh) Release 1, docs/protocol.md sections 6.2 to 6.5.

#include <bit>

#include "codec.hpp"
#include "mesh/tlv.hpp"

namespace mesh::tlv {
using namespace codec;

namespace {

constexpr std::uint8_t kServiceController{0x00};
constexpr std::uint8_t kServiceAgent{0x01};
constexpr std::size_t kVhtCapsSize{6};
constexpr std::size_t kHeFixedSize{3};  // length octet and the two flag octets
constexpr std::uint8_t kMeasurementReportId{39};
constexpr std::uint8_t kBeaconReportType{5};
constexpr std::uint8_t kMaxRcpi{220};
// Clients per BSS that surely fit into one TLV.
constexpr std::size_t kMaxClients{8000};

// The BE field is always there, the other three by their flag.
std::size_t esp_size(std::uint8_t flags) { return 1 + 3 * (1 + static_cast<std::size_t>(std::popcount(static_cast<unsigned>(flags & 0x70U)))); }

bool valid_he_caps(ByteView caps) { return !caps.empty() && caps.size() == caps[0] + kHeFixedSize; }

bool valid_element(ByteView element) { return element.size() >= 2 && element.size() == element[1] + std::size_t{2}; }

Bytes encode_caps(const MacAddr& ruid, Bytes caps, std::size_t size) {
	caps.resize(size);
	return Writer{}.mac(ruid).bytes(caps).take();
}

}  // namespace

Bytes SupportedService::encode() const {
	Bytes services;
	if (controller) services.push_back(kServiceController);
	if (agent) services.push_back(kServiceAgent);
	Writer out;
	put_short_bytes(out, services);
	return out.take();
}

std::optional<SupportedService> SupportedService::decode(ByteView value) {
	Reader in{value};
	SupportedService out;
	get_list(in, [&] {
		const auto service = in.u8();
		if (service == kServiceController) out.controller = true;
		if (service == kServiceAgent) out.agent = true;
	});
	return finish(in, out);
}

Bytes SearchedService::encode() const { return controller ? Bytes{1, kServiceController} : Bytes{0}; }

std::optional<SearchedService> SearchedService::decode(ByteView value) {
	Reader in{value};
	SearchedService out;
	out.controller = false;
	get_list(in, [&] {
		if (in.u8() == kServiceController) out.controller = true;
	});
	return finish(in, out);
}

Bytes RadioId::encode() const { return Writer{}.mac(ruid).take(); }
std::optional<RadioId> RadioId::decode(ByteView value) {
	Reader in{value};
	RadioId out;
	out.ruid = in.mac();
	return finish(in, out);
}

Bytes OperationalBss::encode() const {
	Writer out;
	put_list(out, radios, [](Writer& w, const Radio& radio) {
		w.mac(radio.ruid);
		put_list(w, radio.bss, [](Writer& inner, const Bss& item) {
			inner.mac(item.bssid);
			put_ssid(inner, item.ssid);
		});
	});
	return out.take();
}

std::optional<OperationalBss> OperationalBss::decode(ByteView value) {
	Reader in{value};
	OperationalBss out;
	bool valid{true};
	get_list(in, [&] {
		Radio radio;
		radio.ruid = in.mac();
		get_list(in, [&] {
			Bss item;
			item.bssid = in.mac();
			valid = get_ssid(in, item.ssid) && valid;
			radio.bss.push_back(std::move(item));
		});
		out.radios.push_back(std::move(radio));
	});
	if (!valid) return std::nullopt;
	return finish(in, out);
}

Bytes AssociatedClients::encode() const {
	Writer out;
	put_list(out, bss, [](Writer& w, const Bss& item) {
		const auto count = std::min(item.clients.size(), kMaxClients);
		w.mac(item.bssid).u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i) w.mac(item.clients[i].mac).u16(item.clients[i].seconds);
	});
	return out.take();
}

std::optional<AssociatedClients> AssociatedClients::decode(ByteView value) {
	Reader in{value};
	AssociatedClients out;
	get_list(in, [&] {
		Bss item;
		item.bssid = in.mac();
		get_items(in, in.u16(), [&] {
			Client client;
			client.mac = in.mac();
			client.seconds = in.u16();
			item.clients.push_back(client);
		});
		out.bss.push_back(std::move(item));
	});
	return finish(in, out);
}

Bytes RadioBasicCapabilities::encode() const {
	Writer out;
	out.mac(ruid).u8(max_bss);
	put_list(out, classes, [](Writer& w, const OperatingClass& item) {
		w.u8(item.op_class).u8(to_octet(item.max_eirp_dbm));
		put_short_bytes(w, item.non_operable);
	});
	return out.take();
}

std::optional<RadioBasicCapabilities> RadioBasicCapabilities::decode(ByteView value) {
	Reader in{value};
	RadioBasicCapabilities out;
	out.ruid = in.mac();
	out.max_bss = in.u8();
	get_list(in, [&] {
		OperatingClass item;
		item.op_class = in.u8();
		item.max_eirp_dbm = to_signed(in.u8());
		item.non_operable = get_short_bytes(in);
		out.classes.push_back(std::move(item));
	});
	return finish(in, out);
}

Bytes HtCapabilities::encode() const { return encode_caps(ruid, caps, 1); }
std::optional<HtCapabilities> HtCapabilities::decode(ByteView value) {
	Reader in{value};
	HtCapabilities out;
	out.ruid = in.mac();
	out.caps = to_bytes(in.bytes(1));
	return finish(in, out);
}

Bytes VhtCapabilities::encode() const { return encode_caps(ruid, caps, kVhtCapsSize); }
std::optional<VhtCapabilities> VhtCapabilities::decode(ByteView value) {
	Reader in{value};
	VhtCapabilities out;
	out.ruid = in.mac();
	out.caps = to_bytes(in.bytes(kVhtCapsSize));
	return finish(in, out);
}

Bytes HeCapabilities::encode() const { return Writer{}.mac(ruid).bytes(valid_he_caps(caps) ? caps : Bytes(kHeFixedSize)).take(); }
std::optional<HeCapabilities> HeCapabilities::decode(ByteView value) {
	Reader in{value};
	HeCapabilities out;
	out.ruid = in.mac();
	out.caps = to_bytes(in.rest());
	if (!valid_he_caps(out.caps)) return std::nullopt;
	return finish(in, out);
}

Bytes SteeringPolicy::encode() const {
	Writer out;
	put_macs(out, no_local_steering);
	put_macs(out, no_btm);
	put_list(out, radios, [](Writer& w, const Radio& radio) { w.mac(radio.ruid).u8(radio.policy).u8(radio.utilization_threshold).u8(radio.rcpi_threshold); });
	return out.take();
}

std::optional<SteeringPolicy> SteeringPolicy::decode(ByteView value) {
	Reader in{value};
	SteeringPolicy out;
	out.no_local_steering = get_macs(in);
	out.no_btm = get_macs(in);
	get_list(in, [&] {
		Radio radio;
		radio.ruid = in.mac();
		radio.policy = in.u8();
		radio.utilization_threshold = in.u8();
		radio.rcpi_threshold = in.u8();
		out.radios.push_back(radio);
	});
	return finish(in, out);
}

Bytes MetricReportingPolicy::encode() const {
	Writer out;
	out.u8(interval_seconds);
	put_list(out, radios, [](Writer& w, const Radio& radio) {
		w.mac(radio.ruid).u8(radio.rcpi_threshold).u8(radio.rcpi_hysteresis).u8(radio.utilization_threshold);
		w.u8(bit(radio.traffic_stats, 0x80) | bit(radio.link_metrics, 0x40));
	});
	return out.take();
}

std::optional<MetricReportingPolicy> MetricReportingPolicy::decode(ByteView value) {
	Reader in{value};
	MetricReportingPolicy out;
	out.interval_seconds = in.u8();
	get_list(in, [&] {
		Radio radio;
		radio.ruid = in.mac();
		radio.rcpi_threshold = in.u8();
		radio.rcpi_hysteresis = in.u8();
		radio.utilization_threshold = in.u8();
		const auto flags = in.u8();
		radio.traffic_stats = (flags & 0x80) != 0;
		radio.link_metrics = (flags & 0x40) != 0;
		out.radios.push_back(radio);
	});
	return finish(in, out);
}

Bytes ChannelPreference::encode() const {
	Writer out;
	out.mac(ruid);
	put_list(out, entries, [](Writer& w, const Entry& entry) {
		w.u8(entry.op_class);
		put_short_bytes(w, entry.channels);
		w.u8(static_cast<std::uint8_t>((entry.preference & 0x0FU) << 4U | (entry.reason & 0x0FU)));
	});
	return out.take();
}

std::optional<ChannelPreference> ChannelPreference::decode(ByteView value) {
	Reader in{value};
	ChannelPreference out;
	out.ruid = in.mac();
	get_list(in, [&] {
		Entry entry;
		entry.op_class = in.u8();
		entry.channels = get_short_bytes(in);
		const unsigned flags = in.u8();
		entry.preference = static_cast<std::uint8_t>(flags >> 4U);
		entry.reason = static_cast<std::uint8_t>(flags & 0x0FU);
		out.entries.push_back(std::move(entry));
	});
	return finish(in, out);
}

Bytes TransmitPowerLimit::encode() const { return Writer{}.mac(ruid).u8(to_octet(dbm)).take(); }
std::optional<TransmitPowerLimit> TransmitPowerLimit::decode(ByteView value) {
	Reader in{value};
	TransmitPowerLimit out;
	out.ruid = in.mac();
	out.dbm = to_signed(in.u8());
	return finish(in, out);
}

Bytes ChannelSelectionResponse::encode() const { return Writer{}.mac(ruid).u8(code).take(); }
std::optional<ChannelSelectionResponse> ChannelSelectionResponse::decode(ByteView value) {
	Reader in{value};
	ChannelSelectionResponse out;
	out.ruid = in.mac();
	out.code = in.u8();
	return finish(in, out);
}

Bytes OperatingChannelReport::encode() const {
	Writer out;
	out.mac(ruid);
	put_list(out, entries, [](Writer& w, const Entry& entry) { w.u8(entry.op_class).u8(entry.channel); });
	return out.u8(to_octet(power_dbm)).take();
}

std::optional<OperatingChannelReport> OperatingChannelReport::decode(ByteView value) {
	Reader in{value};
	OperatingChannelReport out;
	out.ruid = in.mac();
	get_list(in, [&] {
		Entry entry;
		entry.op_class = in.u8();
		entry.channel = in.u8();
		out.entries.push_back(entry);
	});
	out.power_dbm = to_signed(in.u8());
	return finish(in, out);
}

Bytes ClientInfo::encode() const { return Writer{}.mac(bssid).mac(station).take(); }
std::optional<ClientInfo> ClientInfo::decode(ByteView value) {
	Reader in{value};
	ClientInfo out;
	out.bssid = in.mac();
	out.station = in.mac();
	return finish(in, out);
}

Bytes ClientCapability::encode() const { return Writer{}.u8(success ? 0 : 1).bytes(frame).take(); }
std::optional<ClientCapability> ClientCapability::decode(ByteView value) {
	Reader in{value};
	ClientCapability out;
	const auto result = in.u8();
	out.success = result == 0;
	out.frame = to_bytes(in.rest());
	return finish(in, out);
}

Bytes ClientAssociationEvent::encode() const { return Writer{}.mac(station).mac(bssid).u8(bit(joined, 0x80)).take(); }
std::optional<ClientAssociationEvent> ClientAssociationEvent::decode(ByteView value) {
	Reader in{value};
	ClientAssociationEvent out;
	out.station = in.mac();
	out.bssid = in.mac();
	out.joined = (in.u8() & 0x80) != 0;
	return finish(in, out);
}

Bytes ApMetricQuery::encode() const {
	Writer out;
	put_macs(out, bssids);
	return out.take();
}
std::optional<ApMetricQuery> ApMetricQuery::decode(ByteView value) {
	Reader in{value};
	ApMetricQuery out;
	out.bssids = get_macs(in);
	return finish(in, out);
}

Bytes ApMetrics::encode() const {
	// Best effort only: no aggregation claimed, all air time, 5 ms (100 x 50 us).
	static constexpr std::array<std::uint8_t, 4> kDefaultEsp{0x80, 0x01, 0xFF, 0x64};
	const bool given = !esp.empty() && esp.size() == esp_size(esp[0]);
	return Writer{}.mac(bssid).u8(channel_utilization).u16(station_count).bytes(given ? ByteView{esp} : ByteView{kDefaultEsp}).take();
}

std::optional<ApMetrics> ApMetrics::decode(ByteView value) {
	Reader in{value};
	ApMetrics out;
	out.bssid = in.mac();
	out.channel_utilization = in.u8();
	out.station_count = in.u16();
	out.esp = to_bytes(in.rest());
	if (out.esp.empty() || out.esp.size() != esp_size(out.esp[0])) return std::nullopt;
	return finish(in, out);
}

Bytes StationMac::encode() const { return Writer{}.mac(station).take(); }
std::optional<StationMac> StationMac::decode(ByteView value) {
	Reader in{value};
	StationMac out;
	out.station = in.mac();
	return finish(in, out);
}

Bytes StationLinkMetrics::encode() const {
	Writer out;
	out.mac(station);
	put_list(out, entries,
	         [](Writer& w, const Entry& entry) { w.mac(entry.bssid).u32(entry.age_ms).u32(entry.downlink_mbps).u32(entry.uplink_mbps).u8(entry.uplink_rcpi); });
	return out.take();
}

std::optional<StationLinkMetrics> StationLinkMetrics::decode(ByteView value) {
	Reader in{value};
	StationLinkMetrics out;
	out.station = in.mac();
	get_list(in, [&] {
		Entry entry;
		entry.bssid = in.mac();
		entry.age_ms = in.u32();
		entry.downlink_mbps = in.u32();
		entry.uplink_mbps = in.u32();
		entry.uplink_rcpi = in.u8();
		out.entries.push_back(entry);
	});
	return finish(in, out);
}

Bytes BeaconMetricsQuery::encode() const {
	Writer out;
	out.mac(station).u8(op_class).u8(channel).mac(bssid).u8(detail);
	put_ssid(out, ssid);
	put_list(
	    out, reports,
	    [](Writer& w, const ChannelReport& report) {
		    const auto count = std::min(report.channels.size(), kMaxCount - 1);
		    w.u8(static_cast<std::uint8_t>(count + 1)).u8(report.op_class).bytes(ByteView{report.channels}.first(count));
	    },
	    1 + kMaxCount);
	put_short_bytes(out, element_ids);
	return out.take();
}

std::optional<BeaconMetricsQuery> BeaconMetricsQuery::decode(ByteView value) {
	Reader in{value};
	BeaconMetricsQuery out;
	out.station = in.mac();
	out.op_class = in.u8();
	out.channel = in.u8();
	out.bssid = in.mac();
	out.detail = in.u8();
	bool valid = get_ssid(in, out.ssid);
	get_list(in, [&] {
		const std::size_t length = in.u8();
		if (length == 0) {
			valid = false;
			return;
		}
		ChannelReport report;
		report.op_class = in.u8();
		report.channels = to_bytes(in.bytes(length - 1));
		out.reports.push_back(std::move(report));
	});
	out.element_ids = get_short_bytes(in);
	if (!valid) return std::nullopt;
	return finish(in, out);
}

Bytes BeaconMetricsResponse::encode() const {
	std::vector<ByteView> whole;
	for (const auto& report : reports)
		if (valid_element(report)) whole.emplace_back(report);
	Writer out;
	out.mac(station).u8(status);
	put_list(out, whole, [](Writer& w, ByteView report) { w.bytes(report); });
	return out.take();
}

std::optional<BeaconMetricsResponse> BeaconMetricsResponse::decode(ByteView value) {
	Reader in{value};
	BeaconMetricsResponse out;
	out.station = in.mac();
	out.status = in.u8();
	get_list(in, [&] {
		Writer element;
		const auto id = in.u8();
		const auto length = in.u8();
		element.u8(id).u8(length).bytes(in.bytes(length));
		out.reports.push_back(element.take());
	});
	return finish(in, out);
}

Bytes SteeringRequest::encode() const {
	Writer out;
	out.mac(bssid).u8(bit(mandate, 0x80) | bit(disassociation_imminent, 0x40) | bit(abridged, 0x20));
	out.u16(window_seconds).u16(disassociation_timer);
	put_macs(out, stations);
	put_list(out, targets, [](Writer& w, const Target& target) { w.mac(target.bssid).u8(target.op_class).u8(target.channel); });
	return out.take();
}

std::optional<SteeringRequest> SteeringRequest::decode(ByteView value) {
	Reader in{value};
	SteeringRequest out;
	out.bssid = in.mac();
	const auto flags = in.u8();
	out.mandate = (flags & 0x80) != 0;
	out.disassociation_imminent = (flags & 0x40) != 0;
	out.abridged = (flags & 0x20) != 0;
	out.window_seconds = in.u16();
	out.disassociation_timer = in.u16();
	out.stations = get_macs(in);
	get_list(in, [&] {
		Target target;
		target.bssid = in.mac();
		target.op_class = in.u8();
		target.channel = in.u8();
		out.targets.push_back(target);
	});
	return finish(in, out);
}

Bytes SteeringBtmReport::encode() const {
	Writer out;
	out.mac(bssid).mac(station).u8(status);
	if (status == 0 && target) out.mac(*target);
	return out.take();
}

std::optional<SteeringBtmReport> SteeringBtmReport::decode(ByteView value) {
	Reader in{value};
	SteeringBtmReport out;
	out.bssid = in.mac();
	out.station = in.mac();
	out.status = in.u8();
	// Whether the target is there does not decide over the rest of the report:
	// it may be missing on success, and is ignored on failure.
	if (in.remaining() > 0) {
		const auto target = in.mac();
		if (out.status == 0) out.target = target;
	}
	return finish(in, out);
}

Bytes AssociationControl::encode() const {
	Writer out;
	out.mac(bssid).u8(allow ? 1 : 0).u16(seconds);
	put_macs(out, stations);
	return out.take();
}

std::optional<AssociationControl> AssociationControl::decode(ByteView value) {
	Reader in{value};
	AssociationControl out;
	out.bssid = in.mac();
	out.allow = in.u8() == 1;
	out.seconds = in.u16();
	out.stations = get_macs(in);
	return finish(in, out);
}

Bytes ApCapability::encode() const {
	return {static_cast<std::uint8_t>(bit(unassociated_on_channel, 0x80) | bit(unassociated_off_channel, 0x40) | bit(agent_steering, 0x20))};
}

std::optional<ApCapability> ApCapability::decode(ByteView value) {
	Reader in{value};
	ApCapability out;
	const auto flags = in.u8();
	out.unassociated_on_channel = (flags & 0x80) != 0;
	out.unassociated_off_channel = (flags & 0x40) != 0;
	out.agent_steering = (flags & 0x20) != 0;
	return finish(in, out);
}

Bytes StationTrafficStats::encode() const {
	return Writer{}.mac(station).u32(tx_bytes).u32(rx_bytes).u32(tx_packets).u32(rx_packets).u32(tx_errors).u32(rx_errors).u32(retries).take();
}

std::optional<StationTrafficStats> StationTrafficStats::decode(ByteView value) {
	Reader in{value};
	StationTrafficStats out;
	out.station = in.mac();
	for (auto* const counter : {&out.tx_bytes, &out.rx_bytes, &out.tx_packets, &out.rx_packets, &out.tx_errors, &out.rx_errors, &out.retries})
		*counter = in.u32();
	return finish(in, out);
}

Bytes ErrorCode::encode() const { return Writer{}.u8(reason).mac(station).take(); }
std::optional<ErrorCode> ErrorCode::decode(ByteView value) {
	Reader in{value};
	ErrorCode out;
	out.reason = in.u8();
	out.station = in.mac();
	return finish(in, out);
}

std::optional<BeaconReport> parse_beacon_report(ByteView element) {
	if (!valid_element(element) || element[0] != kMeasurementReportId) return std::nullopt;
	Reader in{element.subspan(2)};
	in.u8();  // token
	const auto mode = in.u8();
	const auto type = in.u8();
	// Late, incapable or refused: there is no measurement in it.
	if ((mode & 0x07) != 0 || type != kBeaconReportType) return std::nullopt;
	BeaconReport report;
	report.op_class = in.u8();
	report.channel = in.u8();
	in.bytes(8 + 2 + 1);  // start time, duration, frame information
	report.rcpi = in.u8();
	in.u8();  // RSNI
	report.bssid = in.mac();
	in.bytes(1 + 4);  // antenna, parent TSF
	// Above 220 RCPI is reserved or "not measured", which must not look like a strong signal.
	if (!in.ok() || report.rcpi > kMaxRcpi) return std::nullopt;
	return report;
}

}  // namespace mesh::tlv

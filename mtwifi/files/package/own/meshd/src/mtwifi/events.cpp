#include "events.hpp"

#include <algorithm>
#include <cstring>

#include "driver_abi.hpp"

namespace mesh::mtwifi {
namespace {

constexpr std::uint16_t kNetlinkOverrun{4}, kNewLink{16}, kDeleteLink{17};
constexpr std::uint16_t kAttributeName{3}, kAttributeWireless{11}, kAttributeTypeMask{0x3FFF};
constexpr std::uint32_t kFlagUp{1};
constexpr std::uint16_t kCustomEvent{0x8C02};
constexpr std::size_t kCustomEventHeader{16};

// The kernel uses the byte order of the machine here, not that of the network.
struct MessageHeader {
	std::uint32_t length;
	std::uint16_t type, flags;
	std::uint32_t sequence, port;
};
struct LinkHeader {
	std::uint8_t family, unused;
	std::uint16_t type;
	std::uint32_t index, flags, change;
};
struct AttributeHeader {
	std::uint16_t length, type;
};
struct WirelessHeader {
	std::uint16_t length, command;
	std::uint32_t padding1;
	std::uint16_t data_length, oid;
	std::uint32_t padding2;
};
static_assert(sizeof(MessageHeader) == 16 && sizeof(LinkHeader) == 16 && sizeof(AttributeHeader) == 4 && sizeof(WirelessHeader) == kCustomEventHeader);

template <typename T>
std::optional<T> load(ByteView data) {
	if (data.size() < sizeof(T)) return std::nullopt;
	T value;
	std::memcpy(&value, data.data(), sizeof(T));
	return value;
}

MacAddr mac_from(const std::uint8_t (&octets)[6]) {
	MacAddr mac;
	std::copy(std::begin(octets), std::end(octets), mac.octets.begin());
	return mac;
}

StationReport station_report(StationReport::Kind kind, std::uint32_t ifindex, const abi::Station& station) {
	StationReport report;
	report.kind = kind;
	report.ifindex = ifindex;
	report.info.mac = mac_from(station.mac);
	report.info.is_backhaul = station.four_address == 1;
	if (kind == StationReport::Kind::left) {
		// Everything else is uninitialised memory of the driver.
		report.reason = station.leave_reason;
		return report;
	}
	report.connected = station.state == abi::kStationConnected;
	report.info.bssid = mac_from(station.bssid);
	report.info.connected_seconds = station.seconds;
	report.info.signal_dbm = station.signal_dbm;
	report.info.downlink_mbps = station.downlink_mbps;
	report.info.uplink_mbps = station.uplink_mbps;
	report.info.tx_bytes = station.tx_bytes;
	report.info.rx_bytes = station.rx_bytes;
	report.info.tx_packets = station.tx_packets;
	report.info.rx_packets = station.rx_packets;
	report.info.supports_btm = (station.capabilities & abi::kStationSupportsBtm) != 0;
	report.info.supports_beacon = (station.capabilities & abi::kStationSupportsBeacon) != 0;
	return report;
}

void parse_wapp(ByteView data, std::vector<DriverEvent>& out) {
	const auto event = load<abi::WappEvent>(data);
	if (!event) return;
	const ByteView body{event->data};
	const std::uint32_t ifindex{event->ifindex};
	const auto station = [&](StationReport::Kind kind) {
		auto report = station_report(kind, ifindex, *load<abi::Station>(body));
		if (!report.info.mac.is_zero() && !report.info.mac.is_multicast()) out.emplace_back(report);
	};
	switch (static_cast<abi::Event>(event->id)) {
		case abi::Event::station:
			return station(StationReport::Kind::answer);
		case abi::Event::joined:
			return station(StationReport::Kind::joined);
		case abi::Event::left:
			return station(StationReport::Kind::left);
		case abi::Event::uplink:
			return station(StationReport::Kind::uplink);
		case abi::Event::stations_end:
			out.emplace_back(StationListEnd{});
			return;
		case abi::Event::channel_utilization:
			out.emplace_back(UtilizationReport{ifindex, body[0]});
			return;
		case abi::Event::beacon_report: {
			const auto report = *load<abi::BeaconReport>(body);
			if (report.length > sizeof(report.data)) return;
			out.emplace_back(BeaconFragment{mac_from(report.mac), report.last != 0, Bytes(report.data, report.data + report.length)});
			return;
		}
		case abi::Event::beacon_report_end:
			out.emplace_back(BeaconEnd{mac_from(load<abi::BeaconReport>(body)->mac)});
			return;
		case abi::Event::channel_changed: {
			const auto change = *load<abi::ChannelChange>(body);
			out.emplace_back(ChannelReport{change.ifindex, change.channel});
			return;
		}
		case abi::Event::uplink_state: {
			const auto state = *load<abi::UplinkState>(body);
			out.emplace_back(UplinkReport{state.ifindex, state.connected == 1});
			return;
		}
	}
}

void parse_btm_response(ByteView data, std::vector<DriverEvent>& out) {
	const auto header = load<abi::BtmResponseHeader>(data);
	if (!header) return;
	data = data.subspan(sizeof(*header));
	// A single byte is the token of a request that nobody answered.
	if (header->length > data.size() || header->length < 2) return;
	data = data.first(header->length);
	BtmAnswer answer{header->ifindex, mac_from(header->station), data[0], std::nullopt};
	if (answer.status == 0 && data.size() >= 8) {
		MacAddr target;
		std::copy_n(data.begin() + 2, 6, target.octets.begin());
		answer.target = target;
	}
	out.emplace_back(answer);
}

void parse_wireless(ByteView data, std::vector<DriverEvent>& out) {
	while (const auto header = load<WirelessHeader>(data)) {
		if (header->length < 4 || header->length > data.size()) return;
		if (header->command == kCustomEvent && header->length >= kCustomEventHeader) {
			const auto body = data.subspan(kCustomEventHeader, header->length - kCustomEventHeader);
			if (header->data_length <= body.size()) {
				if (header->oid == abi::kOidWapp) parse_wapp(body.first(header->data_length), out);
				if (header->oid == abi::kOidBtmResponse) parse_btm_response(body.first(header->data_length), out);
			}
		}
		data = data.subspan(header->length);
	}
}

void parse_link(ByteView data, bool gone, std::vector<DriverEvent>& out) {
	const auto link = load<LinkHeader>(data);
	if (!link) return;
	LinkEvent event{link->index, {}, (link->flags & kFlagUp) != 0 && !gone, gone};
	bool wireless{false};
	data = data.subspan(sizeof(*link));
	while (const auto attribute = load<AttributeHeader>(data)) {
		if (attribute->length < sizeof(*attribute) || attribute->length > data.size()) break;
		const auto body = data.subspan(sizeof(*attribute), attribute->length - sizeof(*attribute));
		const auto type = attribute->type & kAttributeTypeMask;
		if (type == kAttributeWireless) {
			wireless = true;
			parse_wireless(body, out);
		} else if (type == kAttributeName) {
			event.name.assign(body.begin(), std::find(body.begin(), body.end(), std::uint8_t{0}));
		}
		data = data.subspan(std::min<std::size_t>(data.size(), (attribute->length + 3U) & ~3U));
	}
	// Messages that carry a driver event say nothing new about the interface.
	if (!wireless && !event.name.empty()) out.emplace_back(std::move(event));
}

}  // namespace

std::vector<DriverEvent> parse_netlink(ByteView datagram) {
	std::vector<DriverEvent> out;
	while (const auto header = load<MessageHeader>(datagram)) {
		if (header->length < sizeof(*header) || header->length > datagram.size()) break;
		const auto body = datagram.subspan(sizeof(*header), header->length - sizeof(*header));
		if (header->type == kNetlinkOverrun) out.emplace_back(Overrun{});
		if (header->type == kNewLink || header->type == kDeleteLink) parse_link(body, header->type == kDeleteLink, out);
		datagram = datagram.subspan(std::min<std::size_t>(datagram.size(), (std::size_t{header->length} + 3U) & ~std::size_t{3U}));
	}
	return out;
}

}  // namespace mesh::mtwifi

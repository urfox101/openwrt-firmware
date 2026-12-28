// TLVs of IEEE 1905.1, docs/protocol.md section 6.1.

#include "codec.hpp"
#include "mesh/tlv.hpp"

namespace mesh::tlv {
using namespace codec;

namespace {

constexpr std::uint8_t kBridged{0x80};
constexpr std::size_t kNeighborSize{7};
constexpr std::size_t kTxLinkSize{29};
constexpr std::size_t kRxLinkSize{23};

template <class T>
std::optional<T> decode_mac(ByteView value, MacAddr T::*member) {
	Reader in{value};
	T out;
	out.*member = in.mac();
	return finish(in, out);
}

template <class T>
std::optional<T> decode_octet(ByteView value, std::uint8_t T::*member) {
	Reader in{value};
	T out;
	out.*member = in.u8();
	return finish(in, out);
}

}  // namespace

Bytes AlMac::encode() const { return Writer{}.mac(mac).take(); }
std::optional<AlMac> AlMac::decode(ByteView value) { return decode_mac(value, &AlMac::mac); }

Bytes InterfaceMac::encode() const { return Writer{}.mac(mac).take(); }
std::optional<InterfaceMac> InterfaceMac::decode(ByteView value) { return decode_mac(value, &InterfaceMac::mac); }

Bytes DeviceInformation::encode() const {
	Writer out;
	out.mac(al_mac);
	put_list(out, interfaces, [](Writer& w, const LocalInterface& item) {
		w.mac(item.mac).u16(item.media_type);
		put_short_bytes(w, item.media_info);
	});
	return out.take();
}

std::optional<DeviceInformation> DeviceInformation::decode(ByteView value) {
	Reader in{value};
	DeviceInformation out;
	out.al_mac = in.mac();
	get_list(in, [&] {
		LocalInterface item;
		item.mac = in.mac();
		item.media_type = in.u16();
		item.media_info = get_short_bytes(in);
		out.interfaces.push_back(std::move(item));
	});
	return finish(in, out);
}

Bytes BridgingCapability::encode() const {
	Writer out;
	put_list(out, bridges, [](Writer& w, const std::vector<MacAddr>& members) { put_macs(w, members); });
	return out.take();
}

std::optional<BridgingCapability> BridgingCapability::decode(ByteView value) {
	Reader in{value};
	BridgingCapability out;
	get_list(in, [&] { out.bridges.push_back(get_macs(in)); });
	return finish(in, out);
}

Bytes Non1905Neighbors::encode() const {
	Writer out;
	out.mac(local);
	put_rest(out, neighbors, 6, [](Writer& w, const MacAddr& mac) { w.mac(mac); });
	return out.take();
}

std::optional<Non1905Neighbors> Non1905Neighbors::decode(ByteView value) {
	Reader in{value};
	Non1905Neighbors out;
	out.local = in.mac();
	if (in.remaining() % 6 != 0) return std::nullopt;
	get_items(in, in.remaining() / 6, [&] { out.neighbors.push_back(in.mac()); });
	return finish(in, out);
}

Bytes Neighbors1905::encode() const {
	Writer out;
	out.mac(local);
	put_rest(out, neighbors, kNeighborSize, [](Writer& w, const Neighbor1905& item) { w.mac(item.al_mac).u8(bit(item.bridged, kBridged)); });
	return out.take();
}

std::optional<Neighbors1905> Neighbors1905::decode(ByteView value) {
	Reader in{value};
	Neighbors1905 out;
	out.local = in.mac();
	if (in.remaining() % kNeighborSize != 0) return std::nullopt;
	get_items(in, in.remaining() / kNeighborSize, [&] {
		Neighbor1905 item;
		item.al_mac = in.mac();
		item.bridged = (in.u8() & kBridged) != 0;
		out.neighbors.push_back(item);
	});
	return finish(in, out);
}

Bytes LinkMetricQuery::encode() const {
	Writer out;
	if (neighbor) {
		out.u8(1).mac(*neighbor);
	} else {
		out.u8(0);
	}
	return out.u8(which).take();
}

std::optional<LinkMetricQuery> LinkMetricQuery::decode(ByteView value) {
	Reader in{value};
	LinkMetricQuery out;
	const bool all = in.u8() == 0;
	// Some senders fill in an address even when they ask for all neighbours.
	if (!all || in.remaining() > 1) out.neighbor = in.mac();
	if (all) out.neighbor.reset();
	out.which = in.u8();
	return finish(in, out);
}

Bytes TxLinkMetric::encode() const {
	Writer out;
	out.mac(al_mac).mac(neighbor_al_mac);
	put_rest(out, links, kTxLinkSize, [](Writer& w, const TxLink& link) {
		w.mac(link.local).mac(link.neighbor).u16(link.media_type).u8(bit(link.bridged, 1));
		w.u32(link.errors).u32(link.packets).u16(link.throughput_mbps).u16(link.availability_percent).u16(link.phy_rate_mbps);
	});
	return out.take();
}

std::optional<TxLinkMetric> TxLinkMetric::decode(ByteView value) {
	Reader in{value};
	TxLinkMetric out;
	out.al_mac = in.mac();
	out.neighbor_al_mac = in.mac();
	if (in.remaining() % kTxLinkSize != 0) return std::nullopt;
	get_items(in, in.remaining() / kTxLinkSize, [&] {
		TxLink link;
		link.local = in.mac();
		link.neighbor = in.mac();
		link.media_type = in.u16();
		link.bridged = in.u8() != 0;
		link.errors = in.u32();
		link.packets = in.u32();
		link.throughput_mbps = in.u16();
		link.availability_percent = in.u16();
		link.phy_rate_mbps = in.u16();
		out.links.push_back(link);
	});
	return finish(in, out);
}

Bytes RxLinkMetric::encode() const {
	Writer out;
	out.mac(al_mac).mac(neighbor_al_mac);
	put_rest(out, links, kRxLinkSize, [](Writer& w, const RxLink& link) {
		w.mac(link.local).mac(link.neighbor).u16(link.media_type).u32(link.errors).u32(link.packets).u8(link.rssi_db);
	});
	return out.take();
}

std::optional<RxLinkMetric> RxLinkMetric::decode(ByteView value) {
	Reader in{value};
	RxLinkMetric out;
	out.al_mac = in.mac();
	out.neighbor_al_mac = in.mac();
	if (in.remaining() % kRxLinkSize != 0) return std::nullopt;
	get_items(in, in.remaining() / kRxLinkSize, [&] {
		RxLink link;
		link.local = in.mac();
		link.neighbor = in.mac();
		link.media_type = in.u16();
		link.errors = in.u32();
		link.packets = in.u32();
		link.rssi_db = in.u8();
		out.links.push_back(link);
	});
	return finish(in, out);
}

Bytes LinkMetricResult::encode() const { return {code}; }
std::optional<LinkMetricResult> LinkMetricResult::decode(ByteView value) { return decode_octet(value, &LinkMetricResult::code); }

Bytes SearchedRole::encode() const { return {role}; }
std::optional<SearchedRole> SearchedRole::decode(ByteView value) { return decode_octet(value, &SearchedRole::role); }

Bytes SearchedBand::encode() const { return {band}; }
std::optional<SearchedBand> SearchedBand::decode(ByteView value) { return decode_octet(value, &SearchedBand::band); }

Bytes SupportedRole::encode() const { return {role}; }
std::optional<SupportedRole> SupportedRole::decode(ByteView value) { return decode_octet(value, &SupportedRole::role); }

Bytes SupportedBand::encode() const { return {band}; }
std::optional<SupportedBand> SupportedBand::decode(ByteView value) { return decode_octet(value, &SupportedBand::band); }

Bytes Wsc::encode() const { return message; }
std::optional<Wsc> Wsc::decode(ByteView value) {
	Wsc out;
	out.message = to_bytes(value);
	return out;
}

}  // namespace mesh::tlv

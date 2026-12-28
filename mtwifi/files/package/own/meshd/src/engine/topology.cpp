#include "topology.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <map>

namespace mesh {
namespace {

constexpr std::uint8_t kIdentification{0x15};
constexpr std::size_t kIdentificationText{64};
constexpr std::uint8_t kVendorSpecific{0x0B};
constexpr std::array<std::uint8_t, 4> kMemberList{0x02, 0x4D, 0x44, 0x01};  // OUI and kind

}  // namespace

Tlv identification(const std::string& name, const std::string& manufacturer, const std::string& model) {
	Bytes value;
	for (const auto* text : {&name, &manufacturer, &model}) {
		Bytes field(text->begin(), text->end());
		field.resize(kIdentificationText);
		field.back() = 0;
		value.insert(value.end(), field.begin(), field.end());
	}
	return {kIdentification, value};
}

std::string identified_name(const Cmdu& cmdu) {
	const auto tlv = std::ranges::find(cmdu.tlvs, kIdentification, &Tlv::type);
	if (tlv == cmdu.tlvs.end() || tlv->value.size() < kIdentificationText) return {};
	const auto end = std::find(tlv->value.begin(), tlv->value.begin() + kIdentificationText, std::uint8_t{0});
	return {tlv->value.begin(), end};
}

Tlv member_list(const std::set<MacAddr>& members) {
	Writer out;
	out.bytes(kMemberList);
	std::size_t count{0};
	for (const auto& mac : members)
		if (count++ < kMaxMembers) out.mac(mac);
	return {kVendorSpecific, out.take()};
}

std::optional<std::set<MacAddr>> find_members(const Cmdu& cmdu) {
	for (const auto& tlv : cmdu.tlvs) {
		if (tlv.type != kVendorSpecific) continue;
		Reader in{tlv.value};
		if (!std::ranges::equal(in.bytes(kMemberList.size()), kMemberList)) continue;
		std::set<MacAddr> members;
		while (in.remaining() >= 6 && members.size() < kMaxMembers) members.insert(in.mac());
		return members;
	}
	return std::nullopt;
}

bool is_wireless_media(std::uint16_t media_type) { return media_type >> 8U == 0x01; }

Bytes wireless_info(const MacAddr& bssid, std::uint8_t role, std::uint8_t channel) { return Writer{}.mac(bssid).u8(role).u8(0).u8(channel).u8(0).take(); }

std::optional<std::uint8_t> wireless_role(const tlv::LocalInterface& interface) {
	if (!is_wireless_media(interface.media_type) || interface.media_info.size() < 7) return std::nullopt;
	return interface.media_info[6];
}

void add_neighbors(Cmdu& cmdu, const AbstractionLayer& al, const std::vector<Port>& ports) {
	std::map<MacAddr, tlv::Neighbors1905> by_port;
	for (const auto& neighbor : al.neighbors()) {
		const auto port = std::ranges::find(ports, neighbor.port, &Port::name);
		const auto local = port != ports.end() ? port->mac : al.al_mac();
		auto& entry = by_port[local];
		entry.local = local;
		entry.neighbors.push_back({neighbor.al_mac, neighbor.bridged});
	}
	for (const auto& [mac, entry] : by_port) cmdu.add(entry);
}

Band band_of(std::uint8_t channel) { return channel <= 14 ? Band::ghz2 : Band::ghz5; }

bool needs_radar_check(std::uint8_t channel) { return channel >= 52 && channel <= 144; }

std::vector<std::uint8_t> primary_channels(std::uint8_t op_class, std::uint8_t channel) {
	const auto range = [channel](int first, int last, int step) {
		return channel >= first && channel <= last && (channel - first) % step == 0 ? std::vector<std::uint8_t>{channel} : std::vector<std::uint8_t>{};
	};
	const auto around = [channel](std::initializer_list<int> centers, int reach) {
		std::vector<std::uint8_t> channels;
		if (std::ranges::find(centers, int{channel}) != centers.end())
			for (int offset = -reach; offset <= reach; offset += 4) channels.push_back(static_cast<std::uint8_t>(channel + offset));
		return channels;
	};
	switch (op_class) {
		case 81:
			return range(1, 13, 1);
		case 83:
			return range(1, 9, 1);
		case 84:
			return range(5, 13, 1);
		case 115:
			return range(36, 48, 4);
		case 116:
			return range(36, 44, 8);
		case 117:
			return range(40, 48, 8);
		case 118:
			return range(52, 64, 4);
		case 119:
			return range(52, 60, 8);
		case 120:
			return range(56, 64, 8);
		case 121:
			return range(100, 144, 4);
		case 122:
			return range(100, 140, 8);
		case 123:
			return range(104, 144, 8);
		case 124:
			return range(149, 161, 4);
		case 125:
			return range(149, 165, 4);
		case 126:
			return range(149, 157, 8);
		case 127:
			return range(153, 161, 8);
		case 128:
			return around({42, 58, 106, 122, 138, 155}, 6);
		case 129:
			return around({50, 114}, 14);
		default:
			return {};
	}
}

bool offers_channel(const RadioInfo& radio, std::uint8_t channel) {
	return std::ranges::any_of(radio.classes, [channel](const OperatingClass& item) {
		// Only the 20 MHz classes list the channels themselves.
		const bool narrow =
		    item.op_class == 81 || item.op_class == 115 || item.op_class == 118 || item.op_class == 121 || item.op_class == 124 || item.op_class == 125;
		return narrow && !primary_channels(item.op_class, channel).empty() && std::ranges::find(item.non_operable, channel) == item.non_operable.end();
	});
}

}  // namespace mesh

#include "platform/port_table.hpp"

#include <algorithm>

namespace mesh::platform {
namespace {

bool prefix_and_digits(std::string_view name, std::string_view prefix) {
	if (!name.starts_with(prefix) || name.size() == prefix.size()) return false;
	return std::ranges::all_of(name.substr(prefix.size()), [](char c) { return c >= '0' && c <= '9'; });
}

const InterfaceFacts* find(const std::vector<InterfaceFacts>& members, std::string_view name) {
	const auto it = std::ranges::find(members, name, &InterfaceFacts::name);
	return it == members.end() ? nullptr : &*it;
}

}  // namespace

std::uint16_t wired_media_type(int speed_mbps) {
	if (speed_mbps <= 0) return 0xFFFF;
	// There is no value for more than 1000 Mbit/s, so faster links report gigabit.
	return speed_mbps >= 1000 ? 0x0001 : 0x0000;
}

std::uint16_t wireless_media_type(const WirelessDetails& details) {
	if (details.he) return 0x0108;
	if (details.band == Band::ghz5) return details.vht ? 0x0105 : details.ht ? 0x0104 : 0x0102;
	return details.ht ? 0x0103 : 0x0101;
}

bool station_name(std::string_view name) { return prefix_and_digits(name, "apcli") || prefix_and_digits(name, "apclix"); }

bool wireless_name(std::string_view name) { return prefix_and_digits(name, "ra") || prefix_and_digits(name, "rax") || station_name(name); }

std::vector<Port> make_ports(const std::vector<InterfaceFacts>& members, const std::map<std::string, WirelessDetails>& details) {
	std::vector<Port> ports;
	for (const auto& member : members) {
		if (!member.up || ports.size() >= kMaxPorts) continue;
		Port port;
		port.name = member.name;
		port.mac = member.mac;
		port.wireless = member.wireless;
		if (!member.wireless) {
			port.media_type = wired_media_type(member.speed_mbps);
		} else {
			port.station = station_name(member.name);
			if (const auto known = details.find(member.name); known != details.end()) {
				port.media_type = wireless_media_type(known->second);
				port.bssid = known->second.bssid;
				port.station = known->second.station;
				port.channel = known->second.channel;
			}
			// An access point announces its own address.
			if (port.bssid.is_zero() && !port.station) port.bssid = member.mac;
		}
		ports.push_back(std::move(port));
	}
	std::ranges::sort(ports, {}, &Port::name);
	return ports;
}

SocketChanges plan_sockets(const std::map<std::string, int>& open, const std::vector<InterfaceFacts>& members) {
	SocketChanges changes;
	for (const auto& [name, index] : open) {
		const auto* member = find(members, name);
		if (member == nullptr || member->index != index) changes.close.push_back(name);
	}
	std::size_t count{open.size() - changes.close.size()};
	for (const auto& member : members) {
		const auto known = open.find(member.name);
		if ((known != open.end() && known->second == member.index) || count >= kMaxPorts) continue;
		changes.open.push_back(member);
		++count;
	}
	return changes;
}

bool new_cable(const std::vector<InterfaceFacts>& before, const std::vector<InterfaceFacts>& now) {
	return std::ranges::any_of(now, [&](const InterfaceFacts& member) {
		if (member.wireless || !member.up) return false;
		const auto* old = find(before, member.name);
		return old == nullptr || !old->up || old->index != member.index;
	});
}

std::optional<Frame> decode_frame(const std::string& port, ByteView data, const std::set<MacAddr>& own) {
	if (data.size() > kEthernetHeader + kMaxPayload) return std::nullopt;
	Reader reader{data};
	Frame frame;
	frame.port = port;
	frame.destination = reader.mac();
	frame.source = reader.mac();
	frame.ether_type = reader.u16();
	if (!reader.ok() || frame.source.is_multicast() || frame.source.is_zero() || own.contains(frame.source)) return std::nullopt;
	const bool unicast{own.contains(frame.destination)};
	const bool wanted{(frame.ether_type == kEtherType1905 && (unicast || frame.destination == kMulticast1905)) ||
	                  (frame.ether_type == kEtherTypeLldp && frame.destination == kMulticastLldp)};
	if (!wanted) return std::nullopt;
	const auto payload = reader.rest();
	frame.payload.assign(payload.begin(), payload.end());
	return frame;
}

Bytes encode_frame(const MacAddr& destination, const MacAddr& source, std::uint16_t ether_type, ByteView payload) {
	if (payload.empty() || payload.size() > kMaxPayload || source.is_zero() || destination.is_zero()) return {};
	if (ether_type != kEtherType1905 && ether_type != kEtherTypeLldp) return {};
	Writer writer;
	writer.mac(destination).mac(source).u16(ether_type).bytes(payload);
	return writer.take();
}

}  // namespace mesh::platform

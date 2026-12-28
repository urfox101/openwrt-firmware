// Where unicast goes: to the Ethernet address the device itself sends from. That
// address is one of its interfaces, so it takes the frame in, and the switches
// and access points on the way have learned where it is; its AL MAC may never have
// been a source address, and then an access point has no station to send it to.
// Only for a device heard through a relay that address is unknown (the source is
// the relay's). Then its AL MAC is used, which every 1905 device accepts and
// bridges flood, until a message of its own that was not relayed arrives.

#include "mesh/al.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace mesh {
namespace {

using std::chrono::seconds;

constexpr seconds kDiscoveryInterval{60};
constexpr seconds kNeighborLifetime{70};
constexpr seconds kDeviceLifetime{180};
constexpr seconds kDuplicateLifetime{1};
constexpr seconds kRetryInterval{1};
constexpr int kMaxRetries{3};
constexpr std::size_t kMaxSeen{1024};
constexpr std::size_t kMaxNeighbors{64};
constexpr std::size_t kMaxDevices{64};
constexpr std::size_t kMaxProtected{48};  // leaves room for new ones
constexpr std::size_t kMaxPending{256};

bool is_relayed_type(MessageType type) {
	switch (type) {
		case MessageType::topology_notification:
		case MessageType::autoconfig_search:
		case MessageType::autoconfig_renew:
		case MessageType::push_button_event:
		case MessageType::push_button_join:
			return true;
		default:
			return false;
	}
}

bool is_station_address(const MacAddr& mac) { return !mac.is_zero() && !mac.is_multicast(); }

bool has_port(const std::vector<Port>& ports, const std::string& name) {
	return std::ranges::any_of(ports, [&name](const Port& port) { return port.name == name; });
}

const MacAddr& device_of(const MacAddr& key) { return key; }
const MacAddr& device_of(const std::pair<MacAddr, std::string>& key) { return key.first; }
Time seen_of(const Time& value) { return value; }
template <class Entry>
Time seen_of(const Entry& value) {
	return value.last_seen;
}

// Drops the entry not heard for the longest time. Whoever sends made-up addresses
// must not be able to keep new units out, nor to push ours out.
template <class Table>
void make_room(Table& table, std::size_t limit, const std::set<MacAddr>& keep) {
	if (table.size() < limit) return;
	auto oldest = table.end();
	for (auto entry = table.begin(); entry != table.end(); ++entry)
		if (!keep.contains(device_of(entry->first)) && (oldest == table.end() || seen_of(entry->second) < seen_of(oldest->second))) oldest = entry;
	if (oldest != table.end()) table.erase(oldest);
}

}  // namespace

AbstractionLayer::AbstractionLayer(Transport& transport, MacAddr al_mac, std::uint32_t seed)
    : transport_{transport}, al_mac_{al_mac}, mid_{static_cast<std::uint16_t>(std::minstd_rand{seed}())} {}

std::uint16_t AbstractionLayer::next_mid() {
	// 0 stands for "not chosen yet" in Cmdu.
	if (++mid_ == 0) ++mid_;
	return mid_;
}

bool AbstractionLayer::transmit(const std::string& port, const MacAddr& destination, const Cmdu& cmdu, bool relay) {
	const auto payloads = encode(cmdu, relay);
	bool sent = !payloads.empty();
	for (const auto& payload : payloads) sent = transport_.send(port, destination, kEtherType1905, payload) && sent;
	return sent;
}

void AbstractionLayer::transmit_to(const MacAddr& al_mac, const Cmdu& cmdu) {
	MacAddr address{al_mac};
	std::string port;
	if (const auto device = devices_.find(al_mac); device != devices_.end()) {
		address = device->second.address;
		if (has_port(transport_.ports(), device->second.port)) port = device->second.port;
	}
	transmit(port, address, cmdu, false);
}

std::uint16_t AbstractionLayer::send(const MacAddr& al_mac, Cmdu cmdu, Time now, bool want_ack) {
	if (cmdu.mid == 0) cmdu.mid = next_mid();
	const auto mid = cmdu.mid;
	if (want_ack) {
		// First, because the answer may arrive while still sending.
		const PendingKey key{al_mac, mid};
		if (pending_.size() < kMaxPending || pending_.contains(key)) {
			pending_.insert_or_assign(key, Pending{cmdu, now + kRetryInterval, 0});
		} else {
			log(LogLevel::warning, "too many unacknowledged 1905 messages, sending without repeats");
		}
	}
	transmit_to(al_mac, cmdu);
	return mid;
}

std::uint16_t AbstractionLayer::send_relayed_multicast(Cmdu cmdu, Time /*now*/) {
	if (cmdu.mid == 0) cmdu.mid = next_mid();
	// Without the sender's AL MAC nobody can tell copies apart, and so nobody relays it.
	if (!cmdu.find<tlv::AlMac>()) cmdu.tlvs.insert(cmdu.tlvs.begin(), Tlv{tlv::AlMac::kType, tlv::AlMac{al_mac_}.encode()});
	for (const auto& port : transport_.ports()) transmit(port.name, kMulticast1905, cmdu, true);
	return cmdu.mid;
}

std::uint16_t AbstractionLayer::send_reliable_multicast(Cmdu cmdu, Time now) {
	if (cmdu.mid == 0) cmdu.mid = next_mid();
	if (!cmdu.find<tlv::AlMac>()) cmdu.tlvs.insert(cmdu.tlvs.begin(), Tlv{tlv::AlMac::kType, tlv::AlMac{al_mac_}.encode()});
	send_relayed_multicast(cmdu, now);
	std::vector<MacAddr> targets;
	targets.reserve(devices_.size());
	for (const auto& [al_mac, device] : devices_) targets.push_back(al_mac);
	for (const auto& target : targets) transmit_to(target, cmdu);
	return cmdu.mid;
}

void AbstractionLayer::ack(const Received& request, const std::vector<tlv::ErrorCode>& errors, Time /*now*/) {
	Cmdu cmdu{MessageType::ack, request.cmdu.mid, {}};
	for (const auto& error : errors) cmdu.add(error);
	// Back to where the request came from, which works for unknown senders as well.
	if (request.relayed) {
		transmit_to(request.al_mac, cmdu);
	} else {
		transmit(request.port, request.source, cmdu, false);
	}
}

void AbstractionLayer::receive(const Frame& frame, Time now) {
	if (!is_station_address(frame.source) || frame.source == al_mac_) return;
	const auto ports = transport_.ports();
	const bool lldp = frame.ether_type == kEtherTypeLldp;
	bool for_us = frame.destination == (lldp ? kMulticastLldp : kMulticast1905) || frame.destination == al_mac_;
	for (const auto& port : ports) {
		if (port.mac == frame.source) return;  // our own, came back through a loop
		for_us = for_us || port.mac == frame.destination;
	}
	if (!for_us) return;
	if (lldp) return note_lldp(frame, now);
	if (frame.ether_type != kEtherType1905) return;

	auto cmdu = reassembler_.add(frame.source, frame.payload, now);
	if (!cmdu) return;
	const auto fragments = std::move(reassembler_.fragments_);
	const bool relayed = decode_header(frame.payload)->relay;
	const auto sender = cmdu->find<tlv::AlMac>();
	if (sender && (sender->mac == al_mac_ || !is_station_address(sender->mac))) return;

	if (cmdu->type == MessageType::topology_discovery) {
		if (!sender) return;
		const auto interface = cmdu->find<tlv::InterfaceMac>();
		return note_neighbor(frame, sender->mac, interface ? interface->mac : frame.source, now);
	}

	if (sender) {
		remember(sender->mac, frame.source, frame.port, relayed, now);
	} else if (cmdu->type == MessageType::topology_response && !relayed) {
		// The other message that names its sender.
		if (const auto device = cmdu->find<tlv::DeviceInformation>(); device && device->al_mac != al_mac_ && is_station_address(device->al_mac))
			remember(device->al_mac, frame.source, frame.port, false, now);
	}
	const MacAddr al_mac = sender ? sender->mac : owner(frame.source).value_or(frame.source);
	const bool wants_relay = relayed && sender && frame.destination == kMulticast1905 && is_relayed_type(cmdu->type);
	const auto seen_result = duplicate(Seen{al_mac, cmdu->mid, static_cast<std::uint16_t>(cmdu->type)}, wants_relay, now);
	if (seen_result == SeenResult::drop) return;

	// Whole messages only: later fragments do not name their sender, so copies of
	// them that come round in a loop could not be told from new ones.
	if (wants_relay) {
		for (const auto& port : ports) {
			if (port.name == frame.port) continue;
			for (const auto& fragment : fragments) transport_.send(port.name, kMulticast1905, kEtherType1905, fragment);
		}
	}
	if (seen_result == SeenResult::relay_only) return;
	// Only an answer to something we asked for is of interest, errors included.
	if (cmdu->type == MessageType::ack && pending_.erase(PendingKey{al_mac, cmdu->mid}) == 0) return;
	if (!handler_) return;
	const auto outer = std::exchange(relayed_source_, relayed ? frame.source : MacAddr{});
	handler_(Received{std::move(*cmdu), frame.port, frame.source, al_mac, relayed}, now);
	relayed_source_ = outer;
}

AbstractionLayer::SeenResult AbstractionLayer::duplicate(const Seen& key, bool wants_relay, Time now) {
	const auto expired = [now](const auto& entry) { return now - entry.second.at >= kDuplicateLifetime; };
	if (const auto found = seen_.find(key); found != seen_.end()) {
		if (!expired(*found)) {
			if (wants_relay && !found->second.relayed) {
				found->second.relayed = true;
				return SeenResult::relay_only;
			}
			return SeenResult::drop;
		}
		found->second = SeenState{now, wants_relay};
		return SeenResult::fresh;
	}
	if (seen_.size() >= kMaxSeen) {
		std::erase_if(seen_, expired);
		if (seen_.size() >= kMaxSeen) seen_.erase(std::ranges::min_element(seen_, {}, [](const auto& entry) { return entry.second.at; }));
	}
	seen_.emplace(key, SeenState{now, wants_relay});
	return SeenResult::fresh;
}

bool AbstractionLayer::has_neighbor(const MacAddr& al_mac) const {
	const auto found = neighbors_.lower_bound({al_mac, std::string{}});
	return found != neighbors_.end() && found->first.first == al_mac;
}

std::optional<MacAddr> AbstractionLayer::owner(const MacAddr& address) const {
	for (const auto& [al_mac, device] : devices_)
		if (al_mac == address || device.address == address || device.alias == address) return al_mac;
	for (const auto& [key, neighbor] : neighbors_)
		if (neighbor.interface_mac == address) return neighbor.al_mac;
	return std::nullopt;
}

void AbstractionLayer::note_neighbor(const Frame& frame, const MacAddr& al_mac, const MacAddr& interface_mac, Time now) {
	const std::pair key{al_mac, frame.port};
	if (!neighbors_.contains(key)) make_room(neighbors_, kMaxNeighbors, protected_);
	if (!neighbors_.contains(key) && neighbors_.size() >= kMaxNeighbors) return;
	neighbors_.insert_or_assign(key, Neighbor{al_mac, interface_mac, frame.port, false, now});
	remember(al_mac, frame.source, frame.port, false, now);
	if (const auto device = devices_.find(al_mac); device != devices_.end()) {
		device->second.address = frame.source;
		device->second.port = frame.port;
	}
}

void AbstractionLayer::note_lldp(const Frame& frame, Time now) {
	const auto info = decode_lldp(frame.payload);
	if (!info || info->al_mac == al_mac_) return;
	const std::pair key{info->al_mac, frame.port};
	if (!lldp_seen_.contains(key)) make_room(lldp_seen_, kMaxNeighbors, protected_);
	if (!lldp_seen_.contains(key) && lldp_seen_.size() >= kMaxNeighbors) return;
	lldp_seen_.insert_or_assign(key, now);
}

void AbstractionLayer::remember(const MacAddr& al_mac, const MacAddr& source, const std::string& port, bool relayed, Time now) {
	auto found = devices_.find(al_mac);
	if (found == devices_.end()) {
		make_room(devices_, kMaxDevices, protected_);
		if (devices_.size() >= kMaxDevices) return;
		found = devices_.emplace(al_mac, Device{al_mac, {}, port, now}).first;
	}
	auto& device = found->second;
	device.last_seen = now;
	if (!relayed) device.alias = source;
	// Discovery is never relayed, so what it told is the best there is.
	if (has_neighbor(al_mac)) return;
	if (!relayed) {
		device.address = source;
		device.port = port;
	} else if (device.port != port) {
		device.address = al_mac;
		device.port = port;
	}
}

void AbstractionLayer::learn(const MacAddr& al_mac, const MacAddr& via_source, const std::string& port, Time now) {
	if (al_mac == al_mac_ || !is_station_address(al_mac)) return;
	const auto known = owner(via_source);
	const bool relayed = !is_station_address(via_source) || via_source == relayed_source_ || (known && *known != al_mac);
	remember(al_mac, via_source, port, relayed, now);
}

void AbstractionLayer::protect(const MacAddr& al_mac, bool wanted) {
	if (!wanted) {
		protected_.erase(al_mac);
	} else if (protected_.size() < kMaxProtected) {
		protected_.insert(al_mac);
	}
}

std::vector<Neighbor> AbstractionLayer::neighbors() const {
	std::vector<Neighbor> result;
	result.reserve(neighbors_.size());
	for (const auto& [key, neighbor] : neighbors_) {
		result.push_back(neighbor);
		// A bridge passes the discovery on but keeps LLDP to itself.
		result.back().bridged = !lldp_seen_.contains(key);
	}
	return result;
}

void AbstractionLayer::discover(const Port& port, Time /*now*/) {
	Cmdu cmdu{MessageType::topology_discovery, next_mid(), {}};
	cmdu.add(tlv::AlMac{al_mac_}).add(tlv::InterfaceMac{port.mac});
	transmit(port.name, kMulticast1905, cmdu, false);
	transport_.send(port.name, kMulticastLldp, kEtherTypeLldp, encode_lldp(al_mac_, port.mac));
}

void AbstractionLayer::update_ports(Time now) {
	const auto ports = transport_.ports();
	const auto gone = [&ports](const auto& entry) { return !has_port(ports, entry.first.second); };
	std::erase_if(neighbors_, gone);
	std::erase_if(lldp_seen_, gone);

	const bool all = known_ports_.empty() || now >= next_discovery_;
	if (all) next_discovery_ = now + kDiscoveryInterval;
	const auto before = std::exchange(known_ports_, {});
	for (const auto& port : ports) known_ports_.emplace(port.name, port);
	for (const auto& port : ports) {
		const auto old = before.find(port.name);
		if (all || old == before.end() || old->second.mac != port.mac) discover(port, now);
	}
}

void AbstractionLayer::expire(Time now) {
	std::erase_if(neighbors_, [now](const auto& entry) { return now - entry.second.last_seen >= kNeighborLifetime; });
	std::erase_if(lldp_seen_, [now](const auto& entry) { return now - entry.second >= kNeighborLifetime; });
	std::erase_if(devices_, [now](const auto& entry) { return now - entry.second.last_seen >= kDeviceLifetime; });
	std::erase_if(seen_, [now](const auto& entry) { return now - entry.second.at >= kDuplicateLifetime; });
}

void AbstractionLayer::repeat_unacknowledged(Time now) {
	std::vector<PendingKey> due;
	for (const auto& [key, pending] : pending_)
		if (now >= pending.next) due.push_back(key);
	// Sending and the failure handler may both change the list.
	for (const auto& key : due) {
		const auto found = pending_.find(key);
		if (found == pending_.end() || now < found->second.next) continue;
		if (found->second.retries == kMaxRetries) {
			const auto cmdu = std::move(found->second.cmdu);
			pending_.erase(found);
			if (failure_) failure_(key.first, cmdu, now);
			continue;
		}
		++found->second.retries;
		found->second.next = now + kRetryInterval;
		const auto cmdu = found->second.cmdu;
		transmit_to(key.first, cmdu);
	}
}

void AbstractionLayer::tick(Time now) {
	expire(now);
	update_ports(now);
	repeat_unacknowledged(now);
}

}  // namespace mesh

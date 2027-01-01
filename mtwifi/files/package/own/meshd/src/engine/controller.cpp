#include <algorithm>
#include <deque>
#include <exception>
#include <map>
#include <set>
#include <utility>

#include "local_link.hpp"
#include "mesh/engine.hpp"
#include "steering.hpp"
#include "topology.hpp"

namespace mesh {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

constexpr seconds kOfflineAfter{180};
constexpr seconds kTopologyInterval{60};
constexpr seconds kFirstRetry{5};
constexpr seconds kNotificationDistance{1};
constexpr seconds kMetricsInterval{30};
constexpr seconds kCapabilityInterval{30};
constexpr seconds kPolicyInterval{30};
constexpr seconds kSteeringInterval{1};
constexpr seconds kFirstRenewWait{5};
constexpr seconds kLongestRenewWait{600};
constexpr seconds kNewRadio{10};  // a topology on its way may not have it yet
constexpr seconds kSetupWindow{5};
constexpr int kMaxSetupsPerWindow{16};  // four radios with repeats
constexpr std::uint8_t kReportInterval{10};
constexpr std::uint8_t kRcpiHysteresis{4};

constexpr std::size_t kMaxUnapproved{16};
constexpr std::size_t kMaxRadios{4};
constexpr std::size_t kMaxNetworks{16};
constexpr std::size_t kMaxClients{256};
constexpr std::size_t kMaxNeighbors{32};
constexpr std::size_t kMaxInterfaces{64};
constexpr std::uint8_t kMaxRcpi{220};
constexpr std::uint8_t kBeaconStatusMask{0xC0}, kBeaconUnsupported{0x80};

// Extended capabilities bit 19 (BSS transition) in the body of an association
// request; those of a reassociation have the present AP in front of the elements.
std::optional<bool> supports_btm(ByteView body) {
	const auto walk = [body](std::size_t start) -> std::optional<bool> {
		if (body.size() <= start || body[start] != 0) return std::nullopt;  // the first element is the SSID
		Reader in{body.subspan(start)};
		bool found{false};
		while (in.remaining() > 0) {
			const auto id = in.u8();
			const auto value = in.bytes(in.u8());
			if (!in.ok()) return std::nullopt;
			if (id == 127 && value.size() >= 3) found = (value[2] & 0x08U) != 0;
		}
		return found;
	};
	const auto association = walk(4);
	return association ? association : walk(10);
}

bool is_unicast(const MacAddr& mac) { return !mac.is_zero() && !mac.is_multicast(); }

}  // namespace

struct Controller::Impl {
	struct RadioState {
		MacAddr ruid;
		std::optional<Band> band;
		std::uint8_t channel{0}, op_class{0}, utilization{0};
		std::uint32_t version{0};  // of the networks sent to it, 0: none yet
		Time asked{};              // for them
		bool no_wpa3{false}, backhaul_dropped{false}, others_dropped{false}, refused{false};
	};
	struct Network {
		MacAddr ruid;
		tlv::OperationalBss::Bss bss;
	};
	struct Client {
		MacAddr bssid;
		Time since;
		int signal_dbm{0};
		std::uint32_t downlink_mbps{0}, uplink_mbps{0};
	};
	struct Interface {
		MacAddr mac;
		std::uint16_t media_type{0xFFFF};
		bool station{false};
	};
	struct NeighborLink {
		MacAddr local, al_mac;
	};
	struct Node {
		std::string name;
		bool approved{false}, local{false}, online{false};
		std::optional<Time> last_seen;
		std::vector<RadioState> radios;
		std::vector<Network> networks;
		std::map<MacAddr, Client> clients;
		std::vector<Interface> interfaces;
		std::vector<NeighborLink> neighbors;

		Time next_topology{}, last_topology_query{}, next_metrics{}, next_capability{}, next_policy{};
		seconds topology_retry{kFirstRetry};
		bool capability_known{false}, policy_accepted{false};
		std::uint16_t policy_mid{0};
		std::optional<Time> renew_at;
		seconds renew_wait{kFirstRenewWait};
		Time setup_window{};
		int setups{0};
	};
	using Nodes = std::map<MacAddr, Node>;

	Impl(AbstractionLayer& layer, Options given, wsc::RandomSource source)
	    : al{layer},
	      options{std::move(given)},
	      random{std::move(source)},
	      link{std::make_shared<LocalLink>()},
	      out{layer, link, Messenger::Side::controller},
	      steering{options.steering} {
		link->is_approved = [this](const MacAddr& mac) {
			const auto found = nodes.find(mac);
			return found != nodes.end() && found->second.approved;
		};
		for (const auto& mac : options.approved)
			if (mac != al.al_mac()) {
				nodes[mac].approved = true;
				al.protect(mac, true);
			}
	}
	~Impl() {
		for (const auto& [mac, node] : nodes) al.protect(mac, false);
		link->is_approved = nullptr;
		link->to_controller.clear();
	}
	Impl(const Impl&) = delete;
	Impl& operator=(const Impl&) = delete;

	void drain(Time now) {
		for (const auto& message : out.take()) handle(message, now);
	}
	void handle(const Received& message, Time now);
	void tick(Time now);

	Node* note_applicant(const MacAddr& mac, Time now);
	void on_search(const Received& message, Time now);
	void on_m1(const Received& message, Time now);
	[[nodiscard]] std::vector<BssConfig> choose_networks(RadioState& radio, std::uint8_t max_bss, bool supports_wpa3) const;
	[[nodiscard]] bool is_configured(const Node& node) const;
	[[nodiscard]] Cmdu renew_message() const;
	void warn_other(const MacAddr& mac);

	void on_topology(const MacAddr& mac, Node& node, const Cmdu& cmdu, Time now);
	void on_notification(const MacAddr& mac, Node& node, const Cmdu& cmdu, Time now);
	void on_capabilities(Node& node, const Cmdu& cmdu);
	void on_channels(Node& node, const Cmdu& cmdu);
	void on_metrics(Node& node, const Cmdu& cmdu, Time now);
	void on_client_capability(const Node& node, const Cmdu& cmdu, Time now);
	void on_beacons(const Node& node, const Cmdu& cmdu, Time now);
	void on_btm_report(const Node& node, const Cmdu& cmdu, Time now);
	void on_ack(Node& node, const Cmdu& cmdu, Time now);
	void answer_topology(const Received& request, Time now);

	static RadioState* find_or_add_radio(Node& node, const MacAddr& ruid);
	void place_client(const MacAddr& mac, Node& node, const MacAddr& station, const MacAddr& bssid, Time since);
	[[nodiscard]] bool is_mesh_interface(const MacAddr& mac) const;
	void poll(const MacAddr& mac, Node& node, Time now);
	void send_policy(const MacAddr& mac, Node& node, Time now);
	void members_changed();
	void steer(Time now);
	void carry_out(const Steering::Action& action, Time now);

	struct Uplink {
		MacAddr al_mac;
		bool wireless{false};
	};
	[[nodiscard]] std::map<MacAddr, Uplink> uplinks() const;
	[[nodiscard]] std::string note_of(const Node& node) const;

	AbstractionLayer& al;
	Options options;
	wsc::RandomSource random;
	std::shared_ptr<LocalLink> link;
	Messenger out;
	Steering steering;
	Nodes nodes;
	std::uint32_t version{1};
	bool announced{false}, warned_other{false}, warned_networks{false};
	Time next_steering{};
};

// ---- Devices and their settings

Controller::Impl::Node* Controller::Impl::note_applicant(const MacAddr& mac, Time now) {
	if (!is_unicast(mac)) return nullptr;
	auto found = nodes.find(mac);
	if (found == nodes.end()) {
		const auto waiting = [](const Nodes::value_type& entry) { return !entry.second.approved; };
		if (static_cast<std::size_t>(std::ranges::count_if(nodes, waiting)) >= kMaxUnapproved) {
			auto oldest = nodes.end();
			for (auto entry = nodes.begin(); entry != nodes.end(); ++entry)
				if (waiting(*entry) && (oldest == nodes.end() || entry->second.last_seen < oldest->second.last_seen)) oldest = entry;
			nodes.erase(oldest);
		}
		found = nodes.emplace(mac, Node{}).first;
	}
	auto& node = found->second;
	node.last_seen = now;
	if (!std::exchange(node.online, true)) {
		node.next_topology = node.next_metrics = node.next_capability = node.next_policy = now;
		node.topology_retry = kFirstRetry;
	}
	return &node;
}

void Controller::Impl::on_search(const Received& message, Time now) {
	const auto role = message.cmdu.find<tlv::SearchedRole>();
	const auto band = message.cmdu.find<tlv::SearchedBand>();
	if (!role || role->role != 0 || !band || band->band > static_cast<std::uint8_t>(Band::ghz5)) return;
	auto* node = note_applicant(message.al_mac, now);
	if (node == nullptr) return;
	Cmdu cmdu{MessageType::autoconfig_response, message.cmdu.mid, {}};
	tlv::SupportedService service;
	service.controller = true;
	service.agent = link->agent_present;
	// Our AL MAC is not required here, but without it a device behind another one
	// could not tell whose address the answer came from.
	cmdu.add(tlv::AlMac{al.al_mac()}).add(tlv::SupportedRole{}).add(tlv::SupportedBand{band->band}).add(service);
	cmdu.tlvs.push_back(identification(options.device.device_name, options.device.manufacturer, options.device.model_name));
	out.send(message.al_mac, std::move(cmdu), now);
	// One that has old settings and asks on its own sends its M1 now.
	if (node->approved && !is_configured(*node) && !node->renew_at) node->renew_at = now + node->renew_wait;
}

bool Controller::Impl::is_configured(const Node& node) const {
	if (node.local) return true;
	return !node.radios.empty() && std::ranges::all_of(node.radios, [this](const RadioState& radio) { return radio.version == version; });
}

std::vector<BssConfig> Controller::Impl::choose_networks(RadioState& radio, std::uint8_t max_bss, bool supports_wpa3) const {
	std::vector<BssConfig> chosen;
	std::ranges::copy_if(options.networks, std::back_inserter(chosen), &BssConfig::fronthaul);
	std::ranges::copy_if(options.networks, std::back_inserter(chosen), [](const BssConfig& bss) { return bss.backhaul && !bss.fronthaul; });
	const auto dropped = chosen.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(chosen.size(), std::min<std::size_t>(max_bss, kMaxNetworks)));
	radio.backhaul_dropped = std::any_of(dropped, chosen.end(), [](const BssConfig& bss) { return bss.backhaul; });
	radio.others_dropped = std::any_of(dropped, chosen.end(), [](const BssConfig& bss) { return !bss.backhaul; });
	chosen.erase(dropped, chosen.end());
	radio.no_wpa3 = !supports_wpa3 && std::ranges::any_of(chosen, [](const BssConfig& bss) { return bss.fronthaul && bss.security != Security::wpa2; });
	return chosen;
}

void Controller::Impl::on_m1(const Received& message, Time now) {
	const auto capabilities = message.cmdu.find<tlv::RadioBasicCapabilities>();
	const auto m1 = message.cmdu.find<tlv::Wsc>();
	if (!capabilities || !m1) return;
	const auto info = wsc::inspect_m1(m1->message);
	if (!info || info->al_mac == al.al_mac() || !is_unicast(info->al_mac)) return;
	// Guard against spoofed M1 payloads claiming an approved node's AL MAC from another sender.
	const auto existing = nodes.find(info->al_mac);
	if (existing != nodes.end() && existing->second.approved && message.al_mac != info->al_mac && !message.relayed && message.source != info->al_mac) {
		const auto known_owner = al.owner(message.source);
		if ((known_owner && *known_owner != info->al_mac) || (!known_owner && existing->second.online && al.has_neighbor(info->al_mac))) return;
	}
	al.learn(info->al_mac, message.source, message.port, now);
	auto* node = note_applicant(info->al_mac, now);
	if (node == nullptr) return;
	node->name = !info->device_name.empty() ? info->device_name : info->model_name;
	if (!node->approved) return;

	// Each answer costs two exponentiations per network.
	if (now - node->setup_window >= kSetupWindow) {
		node->setup_window = now;
		node->setups = 0;
	}
	if (++node->setups > kMaxSetupsPerWindow) return;
	auto* radio = find_or_add_radio(*node, capabilities->ruid);
	if (radio == nullptr) return;
	radio->band = info->band;
	radio->asked = now;
	node->policy_accepted = false;  // a restarted agent has forgotten it

	// An empty list would make the device switch its networks off. Nothing set up
	// here yet is no reason for that.
	const auto chosen = choose_networks(*radio, capabilities->max_bss, info->supports_wpa3);
	if (chosen.empty()) return;
	std::optional<std::vector<Bytes>> replies;
	try {
		replies = wsc::build_m2(m1->message, chosen, options.device, random);
	} catch (const std::exception&) {
		log(LogLevel::error, "無法產生金鑰，稍後再回應 " + info->al_mac.str());
		return;
	}
	radio->refused = !replies;
	if (!replies) {
		if (!std::exchange(warned_networks, true)) log(LogLevel::error, "Wi-Fi 名稱或密碼不符規定，無法交給其他裝置");
		return;
	}
	Cmdu cmdu{MessageType::autoconfig_wsc, 0, {}};
	cmdu.add(tlv::RadioId{capabilities->ruid});
	for (auto& reply : *replies) cmdu.add(tlv::Wsc{std::move(reply)});
	radio->version = version;
	if (is_configured(*node)) {
		node->renew_at.reset();
		node->renew_wait = kFirstRenewWait;
	}
	node->next_topology = std::min(node->next_topology, now + seconds{3});
	out.send(info->al_mac, std::move(cmdu), now);
}

Cmdu Controller::Impl::renew_message() const {
	Cmdu cmdu{MessageType::autoconfig_renew, 0, {}};
	cmdu.add(tlv::AlMac{al.al_mac()}).add(tlv::SupportedRole{}).add(tlv::SupportedBand{});
	return cmdu;
}

void Controller::Impl::warn_other(const MacAddr& mac) {
	if (!std::exchange(warned_other, true)) log(LogLevel::warning, "網路上有另一個主控 " + mac.str());
}

// ---- Messages

void Controller::Impl::handle(const Received& message, Time now) {
	const auto& cmdu = message.cmdu;
	switch (cmdu.type) {
		case MessageType::autoconfig_search:
			return on_search(message, now);
		case MessageType::autoconfig_wsc:
			return on_m1(message, now);
		case MessageType::autoconfig_renew:
			return warn_other(message.al_mac);
		default:
			break;
	}
	const auto found = nodes.find(message.al_mac);
	if (found == nodes.end() || !found->second.approved) return;
	const auto& mac = found->first;
	auto& node = *note_applicant(mac, now);
	switch (cmdu.type) {
		case MessageType::topology_query:
			if (!link->agent_present) answer_topology(message, now);
			return;
		case MessageType::topology_response:
			return on_topology(mac, node, cmdu, now);
		case MessageType::topology_notification:
			return on_notification(mac, node, cmdu, now);
		case MessageType::ap_capability_report:
			return on_capabilities(node, cmdu);
		case MessageType::channel_preference_report:
			return out.ack(message, {}, now);
		case MessageType::operating_channel_report:
			out.ack(message, {}, now);
			return on_channels(node, cmdu);
		case MessageType::ap_metrics_response:
		case MessageType::sta_metrics_response:
			return on_metrics(node, cmdu, now);
		case MessageType::client_capability_report:
			return on_client_capability(node, cmdu, now);
		case MessageType::beacon_metrics_response:
			out.ack(message, {}, now);
			return on_beacons(node, cmdu, now);
		case MessageType::client_steering_btm_report:
			out.ack(message, {}, now);
			return on_btm_report(node, cmdu, now);
		case MessageType::ack:
			return on_ack(node, cmdu, now);
		default:
			return;
	}
}

// Without an agent beside us we still belong to the topology.
void Controller::Impl::answer_topology(const Received& request, Time now) {
	Cmdu cmdu{MessageType::topology_response, request.cmdu.mid, {}};
	tlv::SupportedService service;
	service.controller = true;
	cmdu.add(tlv::DeviceInformation{al.al_mac(), {}}).add(service);
	add_neighbors(cmdu, al, {});
	out.send(request.al_mac, std::move(cmdu), now);
}

Controller::Impl::RadioState* Controller::Impl::find_or_add_radio(Node& node, const MacAddr& ruid) {
	const auto found = std::ranges::find(node.radios, ruid, &RadioState::ruid);
	if (found != node.radios.end()) return &*found;
	if (node.radios.size() >= kMaxRadios) return nullptr;
	node.radios.emplace_back().ruid = ruid;
	return &node.radios.back();
}

// A client can be connected to one access point only: the latest one.
void Controller::Impl::place_client(const MacAddr& mac, Node& node, const MacAddr& station, const MacAddr& bssid, Time since) {
	if (!is_unicast(station)) return;
	for (auto& [other_mac, other] : nodes) {
		if (other_mac == mac) continue;
		const auto there = other.clients.find(station);
		if (there == other.clients.end()) continue;
		if (there->second.since >= since) return;
		other.clients.erase(there);
	}
	const auto here = node.clients.find(station);
	if (here == node.clients.end()) {
		if (node.clients.size() < kMaxClients) node.clients.emplace(station, Client{bssid, since, 0, 0, 0});
		return;
	}
	// The age is reported in whole seconds, so small differences mean nothing.
	const auto difference = since > here->second.since ? since - here->second.since : here->second.since - since;
	if (here->second.bssid != bssid) {
		here->second = Client{bssid, since, 0, 0, 0};
	} else if (difference > seconds{2}) {
		here->second.since = since;
	}
}

void Controller::Impl::on_topology(const MacAddr& mac, Node& node, const Cmdu& cmdu, Time now) {
	const auto device = cmdu.find<tlv::DeviceInformation>();
	if (!device || device->al_mac != mac) return;
	node.next_topology = now + kTopologyInterval;
	node.topology_retry = kFirstRetry;
	if (const auto service = cmdu.find<tlv::SupportedService>(); service && service->controller && !node.local) warn_other(mac);

	node.interfaces.clear();
	for (const auto& item : device->interfaces)
		if (node.interfaces.size() < kMaxInterfaces) node.interfaces.push_back({item.mac, item.media_type, wireless_role(item) == kRoleStation});
	node.neighbors.clear();
	for (const auto& list : cmdu.all<tlv::Neighbors1905>())
		for (const auto& neighbor : list.neighbors)
			if (node.neighbors.size() < kMaxNeighbors) node.neighbors.push_back({list.local, neighbor.al_mac});

	if (const auto operational = cmdu.find<tlv::OperationalBss>()) {
		node.networks.clear();
		// A band that was switched off there needs nothing from us any more.
		std::erase_if(node.radios, [&](const RadioState& radio) {
			return now - radio.asked >= kNewRadio &&
			       std::ranges::find(operational->radios, radio.ruid, &tlv::OperationalBss::Radio::ruid) == operational->radios.end();
		});
		for (const auto& radio : operational->radios) {
			const auto before = node.radios.size();
			if (find_or_add_radio(node, radio.ruid) == nullptr) continue;
			if (node.radios.size() != before) {
				// New, or an old one with another address: its channel is unknown and
				// the policy it has names the old one.
				node.policy_accepted = node.capability_known = false;
				node.next_policy = node.next_capability = {};
			}
			for (const auto& bss : radio.bss)
				if (node.networks.size() < kMaxNetworks) node.networks.push_back({radio.ruid, bss});
		}
	}

	std::set<MacAddr> present;
	if (const auto clients = cmdu.find<tlv::AssociatedClients>()) {
		for (const auto& bss : clients->bss) {
			for (const auto& client : bss.clients) {
				if (present.size() >= kMaxClients) break;
				present.insert(client.mac);
				place_client(mac, node, client.mac, bss.bssid, now - seconds{client.seconds});
			}
		}
	}
	std::erase_if(node.clients, [&present](const auto& entry) { return !present.contains(entry.first); });
}

void Controller::Impl::on_notification(const MacAddr& mac, Node& node, const Cmdu& cmdu, Time now) {
	if (const auto event = cmdu.find<tlv::ClientAssociationEvent>()) {
		if (event->joined) {
			place_client(mac, node, event->station, event->bssid, now);
		} else if (const auto client = node.clients.find(event->station); client != node.clients.end() && client->second.bssid == event->bssid) {
			node.clients.erase(client);
		}
	}
	node.next_topology = std::min(node.next_topology, std::max(now, node.last_topology_query + kNotificationDistance));
}

void Controller::Impl::on_capabilities(Node& node, const Cmdu& cmdu) {
	for (const auto& capabilities : cmdu.all<tlv::RadioBasicCapabilities>()) {
		auto* radio = find_or_add_radio(node, capabilities.ruid);
		if (radio == nullptr) continue;
		node.capability_known = true;
		if (!radio->band && !capabilities.classes.empty()) radio->band = capabilities.classes.front().op_class <= 84 ? Band::ghz2 : Band::ghz5;
	}
}

void Controller::Impl::on_channels(Node& node, const Cmdu& cmdu) {
	for (const auto& report : cmdu.all<tlv::OperatingChannelReport>()) {
		if (report.entries.empty()) continue;
		auto* radio = find_or_add_radio(node, report.ruid);
		if (radio == nullptr) continue;
		// Wider classes name the centre; the 20 MHz one, if given, has the channel itself.
		auto entry = std::ranges::find_if(report.entries, [](const auto& item) { return op_class_20mhz(item.channel) == item.op_class; });
		if (entry == report.entries.end()) entry = report.entries.begin();
		radio->channel = entry->channel;
		radio->op_class = entry->op_class;
		radio->band = band_of(entry->channel);
	}
}

void Controller::Impl::on_metrics(Node& node, const Cmdu& cmdu, Time now) {
	for (const auto& metrics : cmdu.all<tlv::ApMetrics>()) {
		const auto network = std::ranges::find_if(node.networks, [&](const Network& item) { return item.bss.bssid == metrics.bssid; });
		if (network == node.networks.end()) continue;
		if (auto* radio = find_or_add_radio(node, network->ruid)) radio->utilization = metrics.channel_utilization;
	}
	for (const auto& metrics : cmdu.all<tlv::StationLinkMetrics>()) {
		const auto client = node.clients.find(metrics.station);
		if (client == node.clients.end()) continue;
		for (const auto& entry : metrics.entries) {
			if (entry.bssid != client->second.bssid || entry.uplink_rcpi > kMaxRcpi) continue;
			client->second.signal_dbm = rcpi_to_dbm(entry.uplink_rcpi);
			client->second.downlink_mbps = entry.downlink_mbps;
			client->second.uplink_mbps = entry.uplink_mbps;
			steering.signal(metrics.station, entry.bssid, client->second.signal_dbm, now - milliseconds{entry.age_ms});
		}
	}
}

void Controller::Impl::on_client_capability(const Node& node, const Cmdu& cmdu, Time now) {
	const auto client = cmdu.find<tlv::ClientInfo>();
	const auto capability = cmdu.find<tlv::ClientCapability>();
	if (!client || !capability || !capability->success || !node.clients.contains(client->station)) return;
	if (const auto btm = supports_btm(capability->frame)) steering.capability(client->station, *btm, now);
}

void Controller::Impl::on_beacons(const Node& node, const Cmdu& cmdu, Time now) {
	const auto response = cmdu.find<tlv::BeaconMetricsResponse>();
	if (!response || !node.clients.contains(response->station)) return;
	if ((response->status & kBeaconStatusMask) == kBeaconUnsupported) return steering.beacon_unsupported(response->station, now);
	const auto is_ours = [this](const MacAddr& bssid) {
		return std::ranges::any_of(nodes, [&](const auto& entry) {
			return entry.second.approved && std::ranges::any_of(entry.second.networks, [&](const Network& item) { return item.bss.bssid == bssid; });
		});
	};
	for (const auto& element : response->reports) {
		const auto report = tlv::parse_beacon_report(element);
		if (report && is_ours(report->bssid)) steering.beacon(response->station, report->bssid, rcpi_to_dbm(report->rcpi), now);
	}
}

void Controller::Impl::on_btm_report(const Node& node, const Cmdu& cmdu, Time now) {
	const auto report = cmdu.find<tlv::SteeringBtmReport>();
	if (!report || !node.clients.contains(report->station)) return;
	steering.btm_status(report->station, report->status, now);
}

void Controller::Impl::on_ack(Node& node, const Cmdu& cmdu, Time now) {
	if (cmdu.mid != 0 && cmdu.mid == node.policy_mid) {
		node.policy_accepted = true;
		node.policy_mid = 0;
	}
	for (const auto& error : cmdu.all<tlv::ErrorCode>())
		if (node.clients.contains(error.station)) steering.unavailable(error.station, now);
}

// ---- What happens on its own

void Controller::Impl::send_policy(const MacAddr& mac, Node& node, Time now) {
	tlv::SteeringPolicy local;
	tlv::MetricReportingPolicy reporting;
	reporting.interval_seconds = kReportInterval;
	for (const auto& radio : node.radios) {
		local.radios.push_back({radio.ruid, 0, 0, 0});  // agents do not steer on their own
		const auto threshold = options.steering.enabled ? dbm_to_rcpi(options.steering.weak_dbm) : std::uint8_t{0};
		reporting.radios.push_back({radio.ruid, threshold, kRcpiHysteresis, 0, false, true});
	}
	Cmdu cmdu{MessageType::policy_config_request, 0, {}};
	cmdu.add(local).add(reporting);
	std::set<MacAddr> members;
	for (const auto& [member, state] : nodes)
		if (state.approved) members.insert(member);
	cmdu.tlvs.push_back(member_list(members));
	node.policy_mid = out.send(mac, std::move(cmdu), now, true);
}

// Everybody has to know whose word counts.
void Controller::Impl::members_changed() {
	for (auto& [mac, node] : nodes) {
		node.policy_accepted = false;
		node.next_policy = {};
	}
}

void Controller::Impl::poll(const MacAddr& mac, Node& node, Time now) {
	if (!node.local && !options.networks.empty() && !is_configured(node)) {
		if (!node.renew_at) node.renew_at = now + node.renew_wait;
		if (now >= *node.renew_at) {
			node.renew_wait = std::min(2 * node.renew_wait, kLongestRenewWait);
			node.renew_at = now + node.renew_wait;
			out.send(mac, renew_message(), now);
		}
	}
	if (now >= node.next_topology) {
		node.last_topology_query = now;
		node.next_topology = now + node.topology_retry;
		node.topology_retry = std::min(2 * node.topology_retry, kTopologyInterval);
		out.send(mac, Cmdu{MessageType::topology_query, 0, {}}, now);
	}
	if (!node.capability_known && now >= node.next_capability) {
		node.next_capability = now + kCapabilityInterval;
		out.send(mac, Cmdu{MessageType::ap_capability_query, 0, {}}, now);
	}
	if (!node.policy_accepted && !node.radios.empty() && now >= node.next_policy) {
		node.next_policy = now + kPolicyInterval;
		send_policy(mac, node, now);
	}
	if (!node.networks.empty() && now >= node.next_metrics) {
		node.next_metrics = now + kMetricsInterval;
		tlv::ApMetricQuery query;
		for (const auto& network : node.networks) query.bssids.push_back(network.bss.bssid);
		Cmdu cmdu{MessageType::ap_metrics_query, 0, {}};
		out.send(mac, std::move(cmdu.add(query)), now);
	}
}

bool Controller::Impl::is_mesh_interface(const MacAddr& mac) const {
	return std::ranges::any_of(nodes, [&mac](const auto& entry) {
		return entry.second.approved && std::ranges::any_of(entry.second.interfaces, [&mac](const Interface& item) { return item.station && item.mac == mac; });
	});
}

void Controller::Impl::steer(Time now) {
	next_steering = now + kSteeringInterval;
	std::vector<Steering::Client> clients;
	std::vector<Steering::Target> targets;
	for (const auto& [mac, node] : nodes) {
		if (!node.approved || !node.online) continue;
		std::map<MacAddr, std::string> names;
		for (const auto& network : node.networks) {
			names.emplace(network.bss.bssid, network.bss.ssid);
			const auto radio = std::ranges::find(node.radios, network.ruid, &RadioState::ruid);
			if (radio == node.radios.end() || network.bss.ssid.empty()) continue;
			targets.push_back({mac, network.bss.bssid, network.bss.ssid, radio->op_class, radio->channel});
		}
		for (const auto& [station, client] : node.clients) {
			const auto name = names.find(client.bssid);
			clients.push_back({station, mac, client.bssid, name != names.end() ? name->second : "", is_mesh_interface(station)});
		}
	}
	for (const auto& action : steering.tick(clients, targets, now)) carry_out(action, now);
}

void Controller::Impl::carry_out(const Steering::Action& action, Time now) {
	if (const auto* ask = std::get_if<Steering::AskCapability>(&action)) {
		Cmdu cmdu{MessageType::client_capability_query, 0, {}};
		out.send(ask->node, std::move(cmdu.add(tlv::ClientInfo{ask->bssid, ask->station})), now);
	} else if (const auto* beacon = std::get_if<Steering::AskBeacon>(&action)) {
		tlv::BeaconMetricsQuery query;
		query.station = beacon->station;
		query.op_class = op_class_20mhz(beacon->channel);
		query.channel = beacon->channel;
		query.bssid = beacon->bssid;
		query.ssid = beacon->ssid;
		Cmdu cmdu{MessageType::beacon_metrics_query, 0, {}};
		out.send(beacon->node, std::move(cmdu.add(query)), now, true);
	} else if (const auto* move = std::get_if<Steering::Move>(&action)) {
		tlv::SteeringRequest request;
		request.bssid = move->bssid;
		request.stations = {move->station};
		request.targets = {{move->target.bssid, move->target.op_class, move->target.channel}};
		Cmdu cmdu{MessageType::client_steering_request, 0, {}};
		out.send(move->node, std::move(cmdu.add(request)), now, true);
		// In case the notification about its arrival gets lost.
		if (const auto target = nodes.find(move->target.node); target != nodes.end())
			target->second.next_topology = std::min(target->second.next_topology, now + seconds{6});
	}
}

void Controller::Impl::tick(Time now) {
	drain(now);
	// Settings may have changed while we were not running.
	if (!std::exchange(announced, true) && !options.networks.empty()) al.send_relayed_multicast(renew_message(), now);

	if (link->agent_present) {
		if (!nodes.contains(al.al_mac())) {
			auto& own = nodes[al.al_mac()];
			own.approved = own.local = true;
			own.name = options.device.device_name;
		}
		note_applicant(al.al_mac(), now);
	} else {
		nodes.erase(al.al_mac());
	}
	for (auto& [mac, node] : nodes) {
		if (node.online && now - *node.last_seen >= kOfflineAfter) {
			node.online = false;
			node.clients.clear();
			node.policy_accepted = false;
			if (node.approved) log(LogLevel::warning, "失去與 " + mac.str() + " 的連線");
		}
		if (node.approved && node.online) poll(mac, node, now);
	}
	if (now >= next_steering) steer(now);
}

// ---- What the user sees

// Shortest way from the controller. Every device is entered once, so no report
// can send this round in circles.
std::map<MacAddr, Controller::Impl::Uplink> Controller::Impl::uplinks() const {
	std::map<MacAddr, std::set<MacAddr>> links;
	const auto connect = [&links](const MacAddr& a, const MacAddr& b) {
		links[a].insert(b);
		links[b].insert(a);
	};
	for (const auto& neighbor : al.neighbors()) connect(al.al_mac(), neighbor.al_mac);
	for (const auto& [mac, node] : nodes)
		if (node.approved && node.online)
			for (const auto& neighbor : node.neighbors) connect(mac, neighbor.al_mac);

	// Wireless when every interface towards the other one is.
	const auto kind = [this](const MacAddr& from, const MacAddr& to) -> std::optional<bool> {
		const auto node = nodes.find(from);
		if (node == nodes.end()) return std::nullopt;
		std::optional<bool> wireless;
		for (const auto& neighbor : node->second.neighbors) {
			if (neighbor.al_mac != to) continue;
			const auto interface = std::ranges::find(node->second.interfaces, neighbor.local, &Interface::mac);
			if (interface != node->second.interfaces.end()) wireless = wireless.value_or(true) && is_wireless_media(interface->media_type);
		}
		return wireless;
	};

	std::map<MacAddr, Uplink> result;
	std::deque<MacAddr> queue{al.al_mac()};
	while (!queue.empty()) {
		const auto parent = queue.front();
		queue.pop_front();
		for (const auto& child : links[parent]) {
			const auto node = nodes.find(child);
			if (child == al.al_mac() || result.contains(child) || node == nodes.end() || !node->second.approved || !node->second.online) continue;
			auto wireless = kind(child, parent);
			if (!wireless) wireless = kind(parent, child);
			result.emplace(child, Uplink{parent, wireless.value_or(false)});
			queue.push_back(child);
		}
	}
	return result;
}

std::string Controller::Impl::note_of(const Node& node) const {
	if (!node.approved || node.local) return {};
	if (options.networks.empty()) return "尚未設定要分享的 Wi-Fi";
	const auto any = [&node](bool RadioState::*flag) { return std::ranges::any_of(node.radios, flag); };
	std::string note;
	const auto add = [&note](const char* text) { note += (note.empty() ? "" : "；") + std::string{text}; };
	if (any(&RadioState::refused)) add("Wi-Fi 名稱或密碼不符規定，無法交給這台裝置");
	if (any(&RadioState::backhaul_dropped)) add("這台裝置的網路數量不足，沒有收到無線回程的設定");
	if (any(&RadioState::others_dropped)) add("這台裝置的網路數量不足，部分 Wi-Fi 沒有設定");
	const auto waiting = [](const RadioState& radio) { return radio.version == 0; };
	if (std::ranges::any_of(node.radios, waiting) && !std::ranges::all_of(node.radios, waiting)) add("這台裝置有一個頻段還沒有拿到設定");
	if (any(&RadioState::no_wpa3)) add("這台裝置不支援 WPA3，改用 WPA2");
	return note;
}

// ---- Interface

Controller::Controller(AbstractionLayer& al, Options options, wsc::RandomSource random)
    : impl_{std::make_unique<Impl>(al, std::move(options), std::move(random))} {}
Controller::~Controller() = default;

std::shared_ptr<LocalLink> Controller::local_link() const { return impl_->link; }

void Controller::receive(const Received& message, Time now) {
	impl_->drain(now);
	impl_->handle(message, now);
}

void Controller::tick(Time now) { impl_->tick(now); }

void Controller::approve(const MacAddr& al_mac, Time now) {
	auto& self = *impl_;
	if (al_mac == self.al.al_mac()) return;
	auto& node = self.nodes[al_mac];
	if (std::exchange(node.approved, true)) return;
	self.al.protect(al_mac, true);
	self.members_changed();
	node.next_topology = node.next_metrics = node.next_capability = node.next_policy = now;
	if (!node.online || self.options.networks.empty()) return;
	node.renew_at = now + node.renew_wait;
	self.out.send(al_mac, self.renew_message(), now);
}

void Controller::remove(const MacAddr& al_mac) {
	auto& self = *impl_;
	if (al_mac == self.al.al_mac() || self.nodes.erase(al_mac) == 0) return;
	self.al.protect(al_mac, false);
	self.members_changed();
}

void Controller::set_networks(std::vector<BssConfig> networks, Time now) {
	auto& self = *impl_;
	if (networks == self.options.networks) return;
	self.options.networks = std::move(networks);
	++self.version;
	self.warned_networks = false;
	for (auto& [mac, node] : self.nodes) {
		node.renew_wait = kFirstRenewWait;
		node.renew_at = now + node.renew_wait;
	}
	if (!self.options.networks.empty()) self.al.send_relayed_multicast(self.renew_message(), now);
}

void Controller::set_steering(const SteeringSettings& settings) {
	auto& self = *impl_;
	const bool tell = settings.enabled != self.options.steering.enabled || settings.weak_dbm != self.options.steering.weak_dbm;
	self.options.steering = settings;
	self.steering.set(settings);
	if (!tell) return;
	self.members_changed();
}

std::vector<NodeStatus> Controller::nodes(Time now) const {
	const auto& self = *impl_;
	const auto uplinks = self.uplinks();
	std::vector<NodeStatus> result;
	result.reserve(self.nodes.size());
	for (const auto& [mac, node] : self.nodes) {
		NodeStatus status;
		status.al_mac = mac;
		status.name = node.name;
		status.approved = node.approved;
		status.online = node.online && node.last_seen && now - *node.last_seen < kOfflineAfter;
		status.configured = node.approved && self.is_configured(node);
		status.last_seen_seconds = node.last_seen ? std::chrono::duration_cast<seconds>(now - *node.last_seen).count() : -1;
		if (const auto uplink = uplinks.find(mac); uplink != uplinks.end()) {
			status.uplink = uplink->second.al_mac;
			status.wireless_uplink = uplink->second.wireless;
		}
		for (const auto& radio : node.radios)
			status.radios.push_back({radio.ruid, radio.band.value_or(band_of(radio.channel)), radio.channel, radio.utilization});
		for (const auto& network : node.networks) status.networks.push_back(network.bss);
		for (const auto& [station, client] : node.clients) {
			if (self.is_mesh_interface(station)) continue;  // it is in the list as a device
			const auto age = std::chrono::duration_cast<seconds>(now - client.since).count();
			status.clients.push_back({station, client.bssid, client.signal_dbm, client.downlink_mbps, client.uplink_mbps,
			                          static_cast<std::uint32_t>(std::max<std::int64_t>(age, 0))});
		}
		status.note = self.note_of(node);
		result.push_back(std::move(status));
	}
	// This device, then the approved ones, then those that wait.
	std::ranges::stable_sort(result, {}, [&](const NodeStatus& status) { return status.al_mac == self.al.al_mac() ? 0 : status.approved ? 1 : 2; });
	return result;
}

std::vector<SteeringRecord> Controller::steering_log(Time now) const { return impl_->steering.log(now); }

}  // namespace mesh

#include "radio.hpp"

#include <algorithm>
#include <cerrno>

#include "requests.hpp"

namespace mesh::mtwifi {
namespace {

using namespace std::chrono_literals;
constexpr std::chrono::seconds kMaxBlock{3600};

bool is_station(const MacAddr& mac) { return !mac.is_zero() && !mac.is_multicast(); }

void wipe(Bytes& data) {
	volatile std::uint8_t* octets = data.data();
	for (std::size_t i{0}; i < data.size(); ++i) octets[i] = 0;
}

bool usable_channel(const RadioInfo& radio, std::uint8_t channel) {
	const auto op_class = op_class_20mhz(channel);
	if (op_class == 0 || (channel > 14) != (radio.band == Band::ghz5)) return false;
	const auto known = std::find_if(radio.classes.begin(), radio.classes.end(), [&](const auto& entry) { return entry.op_class == op_class; });
	if (known == radio.classes.end()) return radio.classes.empty();
	return std::find(known->non_operable.begin(), known->non_operable.end(), channel) == known->non_operable.end();
}

}  // namespace

Radio::Radio(System& system, Processes& processes, Settings& settings) : system_{system}, processes_{processes}, settings_{settings} {}

bool Radio::Network::operator==(const Network& other) const {
	return index == other.index && info.ruid == other.info.ruid && info.bssid == other.info.bssid && info.interface == other.info.interface &&
	       info.config == other.info.config;
}

std::vector<RadioInfo> Radio::radios() const {
	std::vector<RadioInfo> out;
	for (const auto& device : devices_) out.push_back(device.info);
	return out;
}

std::vector<BssInfo> Radio::networks() const {
	std::vector<BssInfo> out;
	for (const auto& network : networks_) out.push_back(network.info);
	return out;
}

std::uint8_t Radio::channel_utilization(const MacAddr& ruid) const {
	const auto* device = by_ruid(ruid);
	return device != nullptr ? device->utilization : std::uint8_t{0};
}

const Radio::Network* Radio::by_bssid(const MacAddr& bssid) const {
	const auto found = std::find_if(networks_.begin(), networks_.end(), [&](const auto& network) { return network.info.bssid == bssid; });
	return found == networks_.end() ? nullptr : &*found;
}

const Radio::Network* Radio::by_index(std::uint32_t index) const {
	const auto found = std::find_if(networks_.begin(), networks_.end(), [&](const auto& network) { return network.index == index; });
	return found == networks_.end() ? nullptr : &*found;
}

const Radio::Device* Radio::by_ruid(const MacAddr& ruid) const {
	const auto found = std::find_if(devices_.begin(), devices_.end(), [&](const auto& device) { return device.info.ruid == ruid; });
	return found == devices_.end() ? nullptr : &*found;
}

bool Radio::apply(const std::map<MacAddr, std::vector<BssConfig>>& networks) {
	std::map<std::string, std::vector<BssConfig>> by_name;
	for (const auto& [ruid, wanted] : networks) {
		const auto* device = by_ruid(ruid);
		if (device == nullptr) return false;
		by_name[device->info.name] = wanted;
	}
	return settings_.want_networks(by_name);
}

bool Radio::send_btm(const BtmRequest& request) {
	const auto* network = by_bssid(request.bssid);
	if (network == nullptr || !table_.contains(request.station, request.bssid)) return false;
	token_ = token_ == 255 ? std::uint8_t{1} : static_cast<std::uint8_t>(token_ + 1);
	const auto command = btm_command(request, network->index, token_);
	return command && system_.write_oid(network->info.interface, abi::kOidWnm | abi::kOidWrite, *command);
}

bool Radio::request_beacon_report(const BeaconRequest& request) {
	const auto* bssid = table_.bssid_of(request.station);
	const auto* network = bssid != nullptr ? by_bssid(*bssid) : nullptr;
	const auto command = beacon_command(request);
	return network != nullptr && command && system_.write_oid(network->info.interface, abi::kOidRrm | abi::kOidWrite, *command);
}

bool Radio::disconnect(const MacAddr& station, const MacAddr& bssid) {
	// The driver looks for the station on all its networks, so make sure that it
	// does not hit a good connection.
	const auto* network = by_bssid(bssid);
	const auto* present = table_.bssid_of(station);
	if (network == nullptr || present == nullptr || *present != bssid || !is_station(station)) return false;
	return system_.set(network->info.interface, "DisConnectSta=" + station.str()) == 0;
}

bool Radio::deny(const Network& network, const MacAddr& station) {
	// The driver adds the entry, and complains when there was nobody to disconnect.
	const auto error = system_.set(network.info.interface, "BlAdd=" + station.str());
	return error == 0 || error == EINVAL;
}

bool Radio::block(const MacAddr& station, const MacAddr& bssid, std::chrono::seconds duration) {
	const auto* network = by_bssid(bssid);
	if (network == nullptr || !is_station(station) || duration <= 0s) return false;
	if (!blocks_.add(station, bssid, now_ + std::min(duration, kMaxBlock))) return false;
	if (deny(*network, station)) return true;
	blocks_.remove(station, bssid);
	return false;
}

bool Radio::unblock(const MacAddr& station, const MacAddr& bssid) {
	if (!blocks_.remove(station, bssid)) return true;
	const auto* network = by_bssid(bssid);
	return network == nullptr || system_.set(network->info.interface, "BlDel=" + station.str()) == 0;
}

void Radio::clear_blocks() {
	const auto active = blocks_.entries();
	for (const auto& entry : active) unblock(entry.station, entry.bssid);
}

bool Radio::offers(Band band, std::uint8_t channel) const {
	return std::all_of(devices_.begin(), devices_.end(), [&](const auto& device) { return device.info.band != band || usable_channel(device.info, channel); });
}

bool Radio::set_channel(const MacAddr& ruid, std::uint8_t channel) {
	const auto* device = by_ruid(ruid);
	if (device == nullptr || settings_.busy() || device->main_interface.empty() || !usable_channel(device->info, channel)) return false;
	if (device->info.channel == channel) return true;
	// The uplink lives on the channel of the unit above and would be cut off.
	if (uplink_bands_.contains(device->info.band)) return false;
	// As a program, because the driver may wait half a second for a running scan.
	processes_.run({"iwpriv", device->main_interface, "set", "Channel=" + std::to_string(channel)}, {}, 10s, now_);
	return true;
}

void Radio::read_device(Device& device, const std::string& interface) {
	device.main_interface = interface;
	device.main_index = system_.index(interface);
	if (const auto channel = system_.channel(interface); channel && *channel != 0) {
		device.info.channel = *channel;
		device.info.op_class = op_class_20mhz(*channel);
	}
	if (const auto power = system_.tx_power_dbm(interface)) device.info.tx_power_dbm = *power;
	if (!device.info.classes.empty()) return;  // the rest never changes while Wi-Fi runs
	const auto read = [&](std::uint16_t oid, std::size_t size) { return system_.read_oid(interface, oid, size).value_or(Bytes{}); };
	device.info.ht_caps = ht_caps(read(abi::kOidHtCaps, sizeof(abi::HtCaps)));
	if (device.info.band == Band::ghz5) device.info.vht_caps = vht_caps(read(abi::kOidVhtCaps, sizeof(abi::VhtCaps)));
	device.info.he_caps = he_caps(read(abi::kOidWifi6Caps, sizeof(abi::Wifi6Caps)));
	device.info.classes = operating_classes(read(abi::kOidOperatingClasses, sizeof(abi::OperatingClasses)), device.info.tx_power_dbm);
}

bool Radio::refresh(const std::optional<WirelessConfig>& config, bool map_active) {
	if (!config) return false;
	std::vector<Network> networks;
	std::vector<Device> devices;
	std::vector<ChannelChanged> channels;
	const auto access_points = config->access_points();
	for (const auto& radio : config->radios()) {
		if (!radio.enabled) continue;
		const auto old = std::find_if(devices_.begin(), devices_.end(), [&](const auto& device) { return device.info.name == radio.name; });
		Device device{old != devices_.end() ? *old : Device{}};
		device.info.name = radio.name;
		device.info.band = radio.band;
		device.info.max_bss = kMaxNetworks;
		// The first interface always exists and its address is that of the radio.
		if (const auto address = system_.address(interface_name(radio.band, false, 0)); address && !address->is_zero()) device.info.ruid = *address;
		if (device.info.ruid.is_zero()) continue;
		device.main_interface.clear();
		for (const auto& point : access_points) {
			if (point.radio != radio.name || !system_.up(point.interface)) continue;
			const auto bssid = system_.address(point.interface);
			const auto index = system_.index(point.interface);
			if (!bssid || bssid->is_zero() || index == 0) continue;
			auto settings = point.config;
			settings.key.clear();
			networks.push_back({{device.info.ruid, *bssid, point.interface, std::move(settings)}, index});
			if (device.main_interface.empty()) {
				const auto channel = device.info.channel;
				read_device(device, point.interface);
				if (channel != 0 && channel != device.info.channel) channels.push_back({device.info.ruid});
			}
		}
		devices.push_back(std::move(device));
	}
	const bool changed{networks != networks_};
	devices_ = std::move(devices);
	networks_ = std::move(networks);
	if (changed) {
		// The interfaces were restarted perhaps, and the driver forgets both then.
		roles_.clear();
		for (const auto& entry : blocks_.entries()) {
			if (const auto* network = by_bssid(entry.bssid)) deny(*network, entry.station);
		}
	}
	if (map_active) apply_roles(networks_);
	for (const auto& event : channels) emit(event);
	return changed;
}

void Radio::apply_roles(const std::vector<Network>& networks) {
	for (const auto& network : networks) {
		const auto& config = network.info.config;
		const auto wanted = static_cast<std::uint8_t>((config.fronthaul ? abi::kRoleFronthaul : 0) | (config.backhaul ? abi::kRoleBackhaul : 0));
		std::optional<std::uint8_t> present;
		if (auto info = system_.read_oid(network.info.interface, abi::kOidBssInfo, abi::kBssInfoSize)) {
			if (info->size() == abi::kBssInfoSize) present = (*info)[abi::kBssInfoRole] & (abi::kRoleFronthaul | abi::kRoleBackhaul);
			wipe(*info);  // the key is in there
		}
		// Zero is no possible role of ours: then the answer has not been filled in,
		// and what we set or else the state after a start of the driver counts.
		if (!present || *present == 0) {
			const auto known = roles_.find(network.index);
			present = known != roles_.end() ? known->second : abi::kRoleFronthaul;
		}
		if (*present == wanted) continue;
		const std::string backhaul{config.backhaul ? "bhbss=1" : "bhbss=0"};
		const std::string fronthaul{config.fronthaul ? "fhbss=1" : "fhbss=0"};
		// Switch on before switching off, so that it is never without a role.
		const bool ok{config.backhaul ? system_.set(network.info.interface, backhaul) == 0 && system_.set(network.info.interface, fronthaul) == 0
		                              : system_.set(network.info.interface, fronthaul) == 0 && system_.set(network.info.interface, backhaul) == 0};
		if (ok) {
			roles_[network.index] = wanted;
			// The driver decides about 4-address links only when a station joins, so
			// a unit that was faster than us has to do that again. 3: only this BSS.
			if (config.backhaul && (*present & abi::kRoleBackhaul) == 0) system_.set(network.info.interface, "DisConnectAllSta=3");
		} else {
			log(LogLevel::warning, "無法設定 " + network.info.interface + " 的 Mesh 角色。");
		}
	}
}

void Radio::restarted() {
	roles_.clear();
	table_.cancel();
	networks_.clear();
	for (auto& device : devices_) device.info.classes.clear();
}

void Radio::poll(Time now) {
	now_ = now;
	for (const auto& entry : blocks_.take_expired(now)) {
		if (const auto* network = by_bssid(entry.bssid)) system_.set(network->info.interface, "BlDel=" + entry.station.str());
	}
	for (auto& report : beacons_.take_finished(now)) {
		if (table_.bssid_of(report.station) != nullptr) emit(report);
	}
}

void Radio::questions(Time now) {
	now_ = now;
	if (networks_.empty()) return;
	const auto ask = [&](abi::Query what, const std::string& interface, std::uint32_t index) {
		return system_.write_oid(interface, abi::kOidWapp | abi::kOidWrite, query(what, index));
	};
	// One question covers the stations of all interfaces.
	table_.begin(now);
	if (!ask(abi::Query::stations, networks_.front().info.interface, networks_.front().index)) table_.cancel();
	for (const auto& device : devices_) {
		if (!device.main_interface.empty()) ask(abi::Query::channel_utilization, device.main_interface, device.main_index);
	}
}

void Radio::events_lost() { table_.cancel(); }

void Radio::handle(const StationReport& report) {
	const auto* network = by_index(report.ifindex);
	if (network == nullptr) return;
	auto info = report.info;
	info.bssid = network->info.bssid;
	info.is_backhaul = info.is_backhaul || !network->info.config.fronthaul;
	switch (report.kind) {
		case StationReport::Kind::answer:
			if (report.connected) table_.update(info, now_);
			return;
		case StationReport::Kind::joined:
			table_.joined(info, now_);
			emit(StationJoined{info.mac, info.bssid});
			return;
		case StationReport::Kind::left:
			if (table_.left(info.mac, info.bssid)) emit(StationLeft{info.mac, info.bssid, report.reason});
			return;
		case StationReport::Kind::uplink:
			return;
	}
}

void Radio::handle(const StationListEnd&) {
	for (const auto& event : table_.end()) emit(event);
}

void Radio::handle(const UtilizationReport& report) {
	const auto* network = by_index(report.ifindex);
	for (auto& device : devices_) {
		if (device.main_index == report.ifindex || (network != nullptr && network->info.ruid == device.info.ruid)) device.utilization = report.value;
	}
}

void Radio::handle(const BtmAnswer& answer) {
	const auto* network = by_index(answer.ifindex);
	const auto* bssid = network != nullptr ? &network->info.bssid : table_.bssid_of(answer.station);
	if (bssid != nullptr) emit(BtmResponse{answer.station, *bssid, answer.status, answer.target});
}

}  // namespace mesh::mtwifi

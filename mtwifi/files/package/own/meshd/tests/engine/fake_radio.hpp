#pragma once
// A Wi-Fi driver that only remembers what it was told.

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "mesh/radio.hpp"

namespace sim {

using namespace mesh;

constexpr MacAddr mac(std::uint8_t a, std::uint8_t b = 0, std::uint8_t c = 0) { return MacAddr{{0x02, 0x00, 0x00, a, b, c}}; }

class FakeRadio : public RadioControl {
public:
	// `unit` makes the addresses unique: radio r is mac(unit, r + 1), its BSS n mac(unit, r + 1, n + 1).
	explicit FakeRadio(std::uint8_t unit) {
		RadioInfo slow;
		slow.ruid = mac(unit, 1);
		slow.name = "radio0";
		slow.band = Band::ghz2;
		slow.channel = 6;
		slow.op_class = 81;
		slow.tx_power_dbm = 20;
		slow.max_bss = 4;
		slow.classes = {{81, 20, {}}};
		slow.ht_caps = {0x5E};
		RadioInfo fast{slow};
		fast.ruid = mac(unit, 2);
		fast.name = "radio1";
		fast.band = Band::ghz5;
		fast.channel = 36;
		fast.op_class = 115;
		fast.classes = {{115, 23, {}}, {118, 23, {}}, {121, 23, {}}, {125, 23, {165}}};
		info = {slow, fast};
	}

	std::vector<RadioInfo> info;
	std::vector<BssInfo> bss;
	std::map<MacAddr, std::vector<BssConfig>> in_force;
	std::vector<StationInfo> clients;
	int applies{0};
	bool apply_works{true}, beacon_works{true};
	// How the outcome gets reported; by default at once.
	std::function<void(std::function<void()>)> later;
	bool restart_works{true};
	std::uint8_t utilization{40};
	std::vector<BtmRequest> btm;
	std::vector<BeaconRequest> beacon;
	std::vector<std::pair<MacAddr, MacAddr>> disconnected, unblocked;
	std::vector<std::pair<MacAddr, std::chrono::seconds>> blocked;
	std::vector<std::pair<MacAddr, std::uint8_t>> channels;
	std::function<void(const BtmRequest&)> on_btm;
	std::function<void(const BeaconRequest&)> on_beacon;

	void emit(const RadioEvent& event) const {
		if (emit_) emit_(event);
	}
	void set_networks(std::size_t radio, const std::vector<BssConfig>& list) {
		const auto ruid = info[radio].ruid;
		std::erase_if(bss, [&](const BssInfo& item) { return item.ruid == ruid; });
		for (std::size_t n = 0; n < list.size(); ++n) {
			BssInfo item{ruid, bssid(radio, n), "wlan", list[n]};
			item.config.key.clear();
			bss.push_back(item);
		}
	}
	[[nodiscard]] MacAddr bssid(std::size_t radio, std::size_t n = 0) const {
		auto address = info[radio].ruid;
		address.octets[5] = static_cast<std::uint8_t>(n + 1);
		return address;
	}
	// As the real driver does when the number of networks changes.
	void change_address(std::size_t radio) {
		const auto old = info[radio].ruid;
		info[radio].ruid.octets[4] = static_cast<std::uint8_t>(old.octets[4] + 0x10);
		for (auto& item : bss) {
			if (item.ruid != old) continue;
			item.ruid = info[radio].ruid;
			item.bssid.octets[4] = item.ruid.octets[4];
		}
		if (const auto entry = in_force.extract(old)) in_force.insert_or_assign(info[radio].ruid, entry.mapped());
		std::erase_if(clients, [&](const StationInfo& item) { return item.bssid.octets[4] == old.octets[4]; });
	}
	bool changes_address{false};  // at the next restart
	StationInfo& join(const MacAddr& station, const MacAddr& at, int dbm = -50) {
		std::erase_if(clients, [&](const StationInfo& item) { return item.mac == station; });
		StationInfo item;
		item.mac = station;
		item.bssid = at;
		item.signal_dbm = static_cast<std::int8_t>(dbm);
		item.downlink_mbps = 100;
		item.uplink_mbps = 50;
		item.supports_btm = true;
		item.supports_beacon = true;
		clients.push_back(item);
		return clients.back();
	}
	[[nodiscard]] bool has(const MacAddr& station) const { return std::ranges::find(clients, station, &StationInfo::mac) != clients.end(); }

	[[nodiscard]] std::vector<RadioInfo> radios() const override { return info; }
	[[nodiscard]] std::vector<BssInfo> networks() const override { return bss; }
	[[nodiscard]] std::vector<StationInfo> stations() const override { return clients; }
	[[nodiscard]] std::uint8_t channel_utilization(const MacAddr&) const override { return utilization; }

	bool apply(const std::map<MacAddr, std::vector<BssConfig>>& networks) override {
		++applies;
		if (!apply_works) return false;
		if (later) {
			later([this, networks] { finish(networks); });
		} else {
			finish(networks);
		}
		return true;
	}
	void finish(const std::map<MacAddr, std::vector<BssConfig>>& networks) {
		if (!restart_works) return emit(ApplyFinished{false});
		for (std::size_t r = 0; r < info.size(); ++r) {
			const auto found = networks.find(info[r].ruid);
			if (found == networks.end()) continue;
			in_force[info[r].ruid] = found->second;
			set_networks(r, found->second);
		}
		if (std::exchange(changes_address, false)) change_address(1);
		emit(NetworksChanged{});
		emit(ApplyFinished{true});
	}
	bool send_btm(const BtmRequest& request) override {
		btm.push_back(request);
		if (on_btm) on_btm(request);
		return true;
	}
	bool request_beacon_report(const BeaconRequest& request) override {
		beacon.push_back(request);
		if (beacon_works && on_beacon) on_beacon(request);
		return beacon_works;
	}
	bool disconnect(const MacAddr& station, const MacAddr& at) override {
		disconnected.emplace_back(station, at);
		std::erase_if(clients, [&](const StationInfo& item) { return item.mac == station && item.bssid == at; });
		emit(StationLeft{station, at, 0});
		return true;
	}
	bool block(const MacAddr& station, const MacAddr&, std::chrono::seconds duration) override {
		blocked.emplace_back(station, duration);
		return true;
	}
	bool unblock(const MacAddr& station, const MacAddr& at) override {
		unblocked.emplace_back(station, at);
		return true;
	}
	bool set_channel(const MacAddr& ruid, std::uint8_t channel) override {
		channels.emplace_back(ruid, channel);
		for (auto& item : info)
			if (item.ruid == ruid) item.channel = channel;
		emit(ChannelChanged{ruid});
		return true;
	}
};

inline Bytes beacon_element(const MacAddr& bssid, int dbm, std::uint8_t channel) {
	Writer out;
	out.u8(39).u8(29).u8(1).u8(0).u8(5).u8(op_class_20mhz(channel)).u8(channel);
	out.u32(0).u32(0).u16(50).u8(0).u8(dbm_to_rcpi(dbm)).u8(60).mac(bssid).u8(0).u32(0);
	return out.take();
}

}  // namespace sim

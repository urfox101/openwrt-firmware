#pragma once

#include <map>
#include <set>

#include "mesh/mtwifi.hpp"
#include "processes.hpp"
#include "settings.hpp"
#include "stations.hpp"

namespace mesh::mtwifi {

class Radio final : public RadioControl {
public:
	Radio(System& system, Processes& processes, Settings& settings);

	[[nodiscard]] std::vector<RadioInfo> radios() const override;
	[[nodiscard]] std::vector<BssInfo> networks() const override;
	[[nodiscard]] std::vector<StationInfo> stations() const override { return table_.list(); }
	[[nodiscard]] std::uint8_t channel_utilization(const MacAddr& ruid) const override;

	bool apply(const std::map<MacAddr, std::vector<BssConfig>>& networks) override;
	bool send_btm(const BtmRequest& request) override;
	bool request_beacon_report(const BeaconRequest& request) override;
	bool disconnect(const MacAddr& station, const MacAddr& bssid) override;
	bool block(const MacAddr& station, const MacAddr& bssid, std::chrono::seconds duration) override;
	bool unblock(const MacAddr& station, const MacAddr& bssid) override;
	void clear_blocks();
	bool set_channel(const MacAddr& ruid, std::uint8_t channel) override;

	// Reads everything again; true when networks or their settings changed.
	bool refresh(const std::optional<WirelessConfig>& config, bool map_active);
	void restarted();  // Wi-Fi: read everything about the radios again
	void poll(Time now);
	void questions(Time now);
	void events_lost();
	// Also true as long as the driver has not told what it offers.
	[[nodiscard]] bool offers(Band band, std::uint8_t channel) const;
	void set_uplink_bands(std::set<Band> bands) { uplink_bands_ = std::move(bands); }

	void handle(const StationReport& report);
	void handle(const StationListEnd& event);
	void handle(const UtilizationReport& report);
	void handle(const BtmAnswer& answer);
	void handle(const BeaconFragment& fragment) { beacons_.add(fragment, now_); }
	void handle(const BeaconEnd& event) { beacons_.end(event.station, now_); }

	void emit(const RadioEvent& event) const {
		if (emit_) emit_(event);
	}

private:
	struct Device {
		RadioInfo info;
		std::string main_interface;
		std::uint32_t main_index{0};
		std::uint8_t utilization{0};
	};
	struct Network {
		BssInfo info;
		std::uint32_t index{0};
		bool operator==(const Network& other) const;
	};

	void read_device(Device& device, const std::string& interface);
	void apply_roles(const std::vector<Network>& networks);
	[[nodiscard]] const Network* by_bssid(const MacAddr& bssid) const;
	[[nodiscard]] const Network* by_index(std::uint32_t index) const;
	[[nodiscard]] const Device* by_ruid(const MacAddr& ruid) const;
	bool deny(const Network& network, const MacAddr& station);

	System& system_;
	Processes& processes_;
	Settings& settings_;

	Time now_{};
	std::vector<Device> devices_;
	std::vector<Network> networks_;
	std::map<std::uint32_t, std::uint8_t> roles_;  // what we set, by interface
	std::set<Band> uplink_bands_;
	StationTable table_;
	BlockList blocks_;
	BeaconCollector beacons_;
	std::uint8_t token_{0};
};

}  // namespace mesh::mtwifi

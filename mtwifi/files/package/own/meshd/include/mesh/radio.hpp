#pragma once
// What the agent needs from the Wi-Fi driver. Implemented by src/mtwifi for the
// real device and by tests/engine/fake_radio.hpp in simulations.

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "mesh/types.hpp"

namespace mesh {

struct StationJoined {
	MacAddr station, bssid;
};
struct StationLeft {
	MacAddr station, bssid;
	std::uint16_t reason{0};
};
struct BtmResponse {
	MacAddr station, bssid;
	std::uint8_t status{0};
	std::optional<MacAddr> target;
};
struct BeaconReports {
	MacAddr station;
	std::vector<Bytes> elements;
};  // one finished answer
struct ChannelChanged {
	MacAddr ruid;
};
struct ApplyFinished {
	bool ok{false};
};  // the outcome of the last accepted apply(), exactly once
struct NetworksChanged {};  // interfaces or their settings are different now
using RadioEvent = std::variant<StationJoined, StationLeft, BtmResponse, BeaconReports, ChannelChanged, ApplyFinished, NetworksChanged>;

struct BtmTarget {
	MacAddr bssid;
	std::uint8_t op_class{0}, channel{0};
};
struct BtmRequest {
	MacAddr station, bssid;
	std::vector<BtmTarget> targets;
	bool disassociation_imminent{false}, abridged{true};
	std::uint16_t disassociation_timer{0};
};
struct BeaconRequest {
	MacAddr station;
	std::uint8_t op_class{0}, channel{0};
	MacAddr bssid;
	std::string ssid;
};

class RadioControl {
public:
	virtual ~RadioControl() = default;
	RadioControl() = default;
	RadioControl(const RadioControl&) = delete;
	RadioControl& operator=(const RadioControl&) = delete;

	void on_event(std::function<void(const RadioEvent&)> handler) { emit_ = std::move(handler); }

	[[nodiscard]] virtual std::vector<RadioInfo> radios() const = 0;
	[[nodiscard]] virtual std::vector<BssInfo> networks() const = 0;
	[[nodiscard]] virtual std::vector<StationInfo> stations() const = 0;
	[[nodiscard]] virtual std::uint8_t channel_utilization(const MacAddr& ruid) const = 0;  // 0..255

	// All radios in one go, so Wi-Fi restarts once. false: refused, nothing changed.
	// true: accepted; ApplyFinished tells later whether it is in force. Must not
	// restart Wi-Fi when the settings are already in force (still ApplyFinished). Networks on radios not in the map, the guest
	// network and anything else not created by meshd stay as they are.
	virtual bool apply(const std::map<MacAddr, std::vector<BssConfig>>& networks) = 0;

	virtual bool send_btm(const BtmRequest& request) = 0;
	virtual bool request_beacon_report(const BeaconRequest& request) = 0;
	virtual bool disconnect(const MacAddr& station, const MacAddr& bssid) = 0;
	virtual bool block(const MacAddr& station, const MacAddr& bssid, std::chrono::seconds duration) = 0;
	virtual bool unblock(const MacAddr& station, const MacAddr& bssid) = 0;
	virtual bool set_channel(const MacAddr& ruid, std::uint8_t channel) = 0;

protected:
	std::function<void(const RadioEvent&)> emit_;
};

}  // namespace mesh

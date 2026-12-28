#pragma once
// Agent and controller. No operating system access: everything goes through the
// abstraction layer, RadioControl and the time passed in.

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "mesh/al.hpp"
#include "mesh/radio.hpp"
#include "mesh/transport.hpp"
#include "mesh/wsc.hpp"

namespace mesh {

class Controller;
struct LocalLink;  // internal: joins an Agent and a Controller of one process

// waiting_for_confirmation: no controller has been chosen here yet, but some are
// there to choose from. waiting_for_settings also lasts until the driver has
// reported that the settings are in force, and while a failure is being retried.
enum class AgentState : std::uint8_t { searching, waiting_for_approval, waiting_for_settings, configured, waiting_for_confirmation };

struct HeardController {
	MacAddr al_mac;
	std::string name;  // untrusted text, empty when it does not tell
	bool operator==(const HeardController&) const = default;
};

struct AgentStatus {
	AgentState state{AgentState::searching};
	std::optional<MacAddr> controller;         // the confirmed one
	std::vector<HeardController> controllers;  // all that answered lately, at most 16
	bool controller_reachable{false};
	std::string problem;  // zh-TW, empty when fine
	// Access points of the controller unit that carry the backhaul network: the only
	// ones the wireless uplink may join, or two agents could join each other and form
	// a loop. Empty until the controller unit has told; the last known ones are kept.
	std::map<Band, UplinkTarget> uplinks;
};

class Agent {
public:
	struct Options {
		wsc::DeviceDescription device;
		// The one the user has confirmed. Without it the agent only lists those it
		// hears, asks nobody for settings and accepts none, see confirm().
		std::optional<MacAddr> controller;
		bool supports_wpa3{false};
		// The ports 1905 runs on, i.e. Transport::ports(). Without it the topology
		// lacks the cables and the kind of uplink, and the agent cannot know which
		// radio carries its own wireless uplink.
		std::function<std::vector<Port>()> ports;
		// Set on the unit that runs the controller, so that its own Wi-Fi takes part
		// in topology and steering. Both share one AbstractionLayer and talk to each
		// other inside the process. To do: create the controller, then the agent with
		// this pointer; hand every message to receive() of both and call tick() of
		// both. Such an agent never searches, never calls RadioControl::apply() or the
		// configured handler, and always counts as approved and configured. In
		// Controller::nodes() it has the AL MAC of the layer and no uplink. The pointer
		// is used in the constructor only; either of the two may be destroyed first.
		Controller* local_controller{nullptr};
	};
	// The networks that came from the controller are in force (ApplyFinished), listed
	// as received. The backhaul network inside is what the wireless uplink has to
	// join. RadioControl itself gets only the fronthaul role: v1 is a star, other
	// units join the controller unit and never an agent.
	using ConfiguredHandler = std::function<void(const MacAddr& controller, const std::vector<BssConfig>& networks)>;

	// al and radio have to outlive it, also its destructor uses al.
	Agent(AbstractionLayer& al, RadioControl& radio, Options options, wsc::RandomSource random);
	~Agent();
	void on_configured(ConfiguredHandler handler);
	// The user's choice of controller, heard already or not. Takes the place of an
	// earlier one; saving it is up to the caller. To forget it, make a new Agent.
	void confirm(const MacAddr& controller);
	void receive(const Received& message, Time now);
	void radio_event(const RadioEvent& event, Time now);
	void tick(Time now);
	[[nodiscard]] AgentStatus status() const;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

struct SteeringSettings {
	bool enabled{false};
	bool dry_run{true};  // decide and log, but do not move anyone
	bool bands{false};   // also between 2.4 and 5 GHz of one device
	int weak_dbm{-72};
	int better_by_db{10};
	std::chrono::seconds weak_for{20};
	std::chrono::seconds quiet_time{300};  // per client after an attempt, doubles after each failure up to 80 min
};

struct NodeStatus {
	MacAddr al_mac;
	std::string name;  // from the M1, untrusted text
	bool approved{false};
	bool online{false};
	bool configured{false};
	std::int64_t last_seen_seconds{0};  // -1: approved, but not heard since the start
	std::optional<MacAddr> uplink;      // AL MAC of the device it hangs on
	bool wireless_uplink{false};
	struct Radio {
		MacAddr ruid;
		Band band{};
		std::uint8_t channel{0}, utilization{0};
	};
	struct Client {
		MacAddr mac, bssid;
		int signal_dbm{0};
		std::uint32_t downlink_mbps{0}, uplink_mbps{0};
		std::uint32_t seconds{0};
	};
	std::vector<Radio> radios;
	std::vector<tlv::OperationalBss::Bss> networks;
	std::vector<Client> clients;
	std::string note;  // zh-TW, what is not as wished, empty when fine
};

struct SteeringRecord {
	std::int64_t seconds_ago{0};
	MacAddr station, from, to;
	std::string result;  // zh-TW
};

class Controller {
public:
	struct Options {
		wsc::DeviceDescription device;
		std::vector<BssConfig> networks;  // the same set for every band
		std::vector<MacAddr> approved;    // only these ever get the Wi-Fi keys
		SteeringSettings steering;
	};
	// al has to outlive it, also its destructor uses al.
	Controller(AbstractionLayer& al, Options options, wsc::RandomSource random);
	~Controller();
	void receive(const Received& message, Time now);
	void tick(Time now);

	// Changes take effect at once: approval answers a waiting agent, new networks
	// are announced with a renew message. Persisting them is up to the caller.
	void approve(const MacAddr& al_mac, Time now);
	void remove(const MacAddr& al_mac);
	void set_networks(std::vector<BssConfig> networks, Time now);
	void set_steering(const SteeringSettings& settings);

	[[nodiscard]] std::vector<NodeStatus> nodes(Time now) const;
	[[nodiscard]] std::vector<SteeringRecord> steering_log(Time now) const;  // newest first, at most 50

private:
	friend class Agent;
	[[nodiscard]] std::shared_ptr<LocalLink> local_link() const;

	struct Impl;
	std::unique_ptr<Impl> impl_;
};

// Whether the wireless uplink may join the LAN bridge. Pure so it can be tested
// against every order of events: a loop takes the whole home network down.
struct UplinkInputs {
	bool enabled{false};
	bool associated{false};                    // wireless uplink connected
	bool four_address{false};                  // and carrying the devices behind us with their own MAC
	bool cable_connected{false};               // any LAN/WAN port of the bridge has a carrier
	bool port_settling{false};                 // a bridge port is still listening/learning, or (for one update) another cable was plugged in
	std::optional<bool> cable_reaches_uplink;  // result of the probe, nullopt: not known yet
	bool loop_detected{false};
};
enum class UplinkState : std::uint8_t { off, connecting, checking, standby, active, blocked };
class UplinkPolicy {
public:
	// Two agents joined by a cable, both with a wireless uplink, must not act in
	// step: neither would see the way through the other. So waiting times depend on
	// the seed. Give every device another one, made from its AL MAC or random.
	explicit UplinkPolicy(std::uint32_t seed = 1) : random_{seed} {}

	// `active` is the only state in which the uplink may be a bridge member. Any new
	// cable or lost association leaves it at once; joining needs a fresh probe.
	// With a cable it leaves twice more to repeat the probe: 5 to 15 s after joining,
	// and 5 to 6 minutes later for as long as spanning tree needs.
	UplinkState update(const UplinkInputs& inputs, Time now);
	[[nodiscard]] bool wants_probe() const { return wants_probe_; }

private:
	UplinkState state_{UplinkState::off};
	bool wants_probe_{false};
	bool had_cable_{false};
	bool had_link_{false};
	std::optional<bool> same_network_;  // probe result newer than the last change
	std::optional<Time> denied_since_;  // first of the probes in a row that found no way through the cable
	Time next_probe_{};
	std::optional<Time> verify_at_;  // next look after joining with a cable
	int looks_{0};                   // begun since the last change
	std::minstd_rand random_;
	std::chrono::milliseconds hold_jitter_{0};
	std::chrono::seconds hold_{0};  // length of the last block, 0: never blocked
	Time hold_until_{};
};

}  // namespace mesh

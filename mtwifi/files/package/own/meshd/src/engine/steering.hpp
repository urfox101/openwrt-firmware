#pragma once
// Decides which weak client should move where. Pure: fed with what the agents
// report, returns what to ask or order. docs/protocol.md section 8.3.

#include <deque>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "mesh/engine.hpp"

namespace mesh {

class Steering {
public:
	struct Client {
		MacAddr station, node, bssid;
		std::string ssid;
		bool is_backhaul{false};
	};
	struct Target {
		MacAddr node, bssid;
		std::string ssid;
		std::uint8_t op_class{0}, channel{0};  // channel 0: unknown, cannot be used
	};

	struct AskCapability {
		MacAddr station, node, bssid;
	};
	// bssid is all FF when several targets share the channel.
	struct AskBeacon {
		MacAddr station, node, bssid;
		std::string ssid;
		std::uint8_t channel{0};
	};
	struct Move {
		MacAddr station, node, bssid;
		Target target;
	};
	using Action = std::variant<AskCapability, AskBeacon, Move>;

	explicit Steering(const SteeringSettings& settings) : settings_{settings} {}
	void set(const SteeringSettings& settings) { settings_ = settings; }

	void signal(const MacAddr& station, const MacAddr& bssid, int dbm, Time measured);
	void beacon(const MacAddr& station, const MacAddr& bssid, int dbm, Time now);
	// The station cannot measure, so there is no point in asking again soon.
	void beacon_unsupported(const MacAddr& station, Time now);
	void capability(const MacAddr& station, bool supports_btm, Time now);
	void btm_status(const MacAddr& station, std::uint8_t status, Time now);
	// The agent does not know the station (any more).
	void unavailable(const MacAddr& station, Time now);

	[[nodiscard]] std::vector<Action> tick(const std::vector<Client>& clients, const std::vector<Target>& targets, Time now);
	[[nodiscard]] std::vector<SteeringRecord> log(Time now) const;  // newest first
	[[nodiscard]] std::size_t tracked() const { return stations_.size(); }

private:
	struct Reading {
		int dbm{0};
		Time when;
	};
	struct Attempt {
		MacAddr target;
		Time deadline;
		std::uint64_t record{0};
	};
	struct Station {
		Time last_seen;
		MacAddr bssid;
		std::optional<Reading> signal;
		std::optional<Time> weak_since, strong_since;
		int band_questions{0};  // about 5 GHz, unanswered so far
		std::optional<bool> supports_btm;
		std::optional<Time> asked_capability, asked_beacon;
		std::optional<Time> no_beacon_until;
		std::uint32_t next_channel{0};  // which of the possible channels to ask about next
		std::map<MacAddr, Reading> beacons;
		std::optional<Attempt> attempt;
		std::optional<Time> quiet_until;
		int failures{0};
	};
	struct Record {
		std::uint64_t id{0};
		Time when;
		SteeringRecord content;
	};

	Station* find_or_add(const MacAddr& station, Time now);
	void follow_attempt(const MacAddr& mac, Station& station, Time now);
	void finish(const MacAddr& mac, Station& station, bool success, const std::string& result);
	std::optional<Action> consider(const Client& client, Station& station, const std::vector<Target>& targets, Time now);
	std::optional<Action> consider_5ghz(const Client& client, Station& station, const std::vector<Target>& targets, Time now);
	std::optional<Action> move(const Client& client, Station& station, const Target& target, int dbm, Time now);
	std::optional<Action> ask_beacon(const Client& client, Station& station, const std::vector<const Target*>& targets, Time now);
	std::uint64_t record(const Client& client, const Target& target, std::string result, Time now);
	void begin_quiet_time(Station& station, Time now) const;

	SteeringSettings settings_;
	std::map<MacAddr, Station> stations_;
	std::deque<Record> records_;
	std::uint64_t next_record_{1};
};

}  // namespace mesh

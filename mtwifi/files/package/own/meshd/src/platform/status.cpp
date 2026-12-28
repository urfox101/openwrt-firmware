#include "platform/status.hpp"

#include "platform/json.hpp"

namespace mesh::platform {
namespace {

const char* name(Role role) {
	switch (role) {
		case Role::controller:
			return "controller";
		case Role::agent:
			return "agent";
		case Role::automatic:
			break;
	}
	return "auto";
}

const char* name(Band band) { return band == Band::ghz5 ? "5g" : "2g"; }

const char* name(Security security) {
	switch (security) {
		case Security::wpa2_wpa3:
			return "wpa2-wpa3";
		case Security::wpa3:
			return "wpa3";
		case Security::wpa2:
			break;
	}
	return "wpa2";
}

const char* name(DriverState state) {
	switch (state) {
		case DriverState::off:
			return "off";
		case DriverState::restart_needed:
			return "restart-needed";
		case DriverState::ready:
			return "ready";
		case DriverState::unknown:
			break;
	}
	return "unknown";
}

const char* name(AgentState state) {
	switch (state) {
		case AgentState::waiting_for_confirmation:
			return "waiting-for-confirmation";
		case AgentState::waiting_for_approval:
			return "waiting-for-approval";
		case AgentState::waiting_for_settings:
			return "waiting-for-settings";
		case AgentState::configured:
			return "configured";
		case AgentState::searching:
			break;
	}
	return "searching";
}

const char* name(UplinkState state) {
	switch (state) {
		case UplinkState::connecting:
			return "connecting";
		case UplinkState::checking:
			return "checking";
		case UplinkState::standby:
			return "standby";
		case UplinkState::active:
			return "active";
		case UplinkState::blocked:
			return "blocked";
		case UplinkState::off:
			break;
	}
	return "off";
}

void mac_or_null(JsonWriter& json, std::string_view key, const std::optional<MacAddr>& mac) {
	json.key(key);
	if (mac) {
		json.mac(*mac);
	} else {
		json.null();
	}
}

void write_target(JsonWriter& json, std::string_view key, const std::optional<UplinkTarget>& target) {
	json.key(key);
	if (target) {
		json.begin_object().field("bssid", target->bssid).field("channel", int{target->channel}).end_object();
	} else {
		json.null();
	}
}

void write_node(JsonWriter& json, const NodeStatus& node, const MacAddr& own) {
	json.begin_object();
	json.field("al_mac", node.al_mac).field("name", node.name).field("local", node.al_mac == own);
	json.field("approved", node.approved).field("online", node.online).field("configured", node.configured);
	json.field("last_seen", std::int64_t{node.last_seen_seconds});
	mac_or_null(json, "uplink", node.uplink);
	json.field("wireless_uplink", node.wireless_uplink);
	json.field("note", node.note);
	json.key("radios").begin_array();
	for (const auto& radio : node.radios) {
		json.begin_object().field("ruid", radio.ruid).field("band", name(radio.band)).field("channel", int{radio.channel});
		json.field("utilization", int{radio.utilization}).end_object();
	}
	json.end_array().key("networks").begin_array();
	for (const auto& bss : node.networks) json.begin_object().field("bssid", bss.bssid).field("ssid", bss.ssid).end_object();
	json.end_array().key("clients").begin_array();
	for (const auto& client : node.clients) {
		json.begin_object().field("mac", client.mac).field("bssid", client.bssid).field("signal", client.signal_dbm);
		json.field("down_mbps", std::int64_t{client.downlink_mbps}).field("up_mbps", std::int64_t{client.uplink_mbps});
		json.field("seconds", std::int64_t{client.seconds}).end_object();
	}
	json.end_array().end_object();
}

}  // namespace

DriverState driver_state(std::string_view now, std::string_view at_boot) {
	const auto known = [](std::string_view value) { return value == "0" || value == "3"; };
	if (!known(now) || !known(at_boot)) return DriverState::unknown;
	if (now != at_boot) return DriverState::restart_needed;
	return now == "3" ? DriverState::ready : DriverState::off;
}

std::string map_mode_of(std::string_view profile) {
	constexpr std::string_view key{"MapMode="};
	std::string value;
	while (!profile.empty()) {
		const auto end = profile.find('\n');
		auto line = profile.substr(0, end);
		profile.remove_prefix(end == std::string_view::npos ? profile.size() : end + 1);
		while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
		if (!line.starts_with(key)) continue;
		if (!value.empty()) return {};
		value = line.substr(key.size());
	}
	return value;
}

NodeStatus describe_self(const MacAddr& al_mac, std::string name, const RadioControl& radio) {
	NodeStatus node;
	node.al_mac = al_mac;
	node.name = std::move(name);
	node.approved = node.online = node.configured = true;
	for (const auto& r : radio.radios()) node.radios.push_back({r.ruid, r.band, r.channel, radio.channel_utilization(r.ruid)});
	for (const auto& bss : radio.networks()) node.networks.push_back({bss.bssid, bss.config.ssid});
	for (const auto& s : radio.stations()) {
		node.clients.push_back({s.mac, s.bssid, s.signal_dbm, s.downlink_mbps, s.uplink_mbps, s.connected_seconds});
	}
	return node;
}

std::string status_json(const StatusInput& input) {
	const auto& config = input.config;
	JsonWriter json;
	json.begin_object().field("ok", true).field("running", input.running).field("version", input.version).field("enabled", config.enabled);
	json.field("role", input.controller ? "controller" : "agent").field("configured_role", name(config.role));
	json.field("al_mac", input.al_mac).field("driver", name(input.driver)).field("repeater", input.repeater);

	json.key("problems").begin_array();
	for (const auto& problem : input.problems) json.text(problem);
	json.end_array().key("ports").begin_array();
	for (const auto& port : input.ports) {
		json.begin_object().field("name", port.name).field("mac", port.mac).field("media_type", int{port.media_type});
		json.field("wireless", port.wireless);
		if (port.wireless) json.field("bssid", port.bssid).field("station", port.station).field("channel", int{port.channel});
		json.end_object();
	}
	json.end_array();

	json.key("uplink").begin_object().field("enabled", config.uplink).field("band", name(config.uplink_band)).field("state", name(input.uplink));
	json.field("associated", input.uplink_associated).field("four_address", input.uplink_four_address);
	json.field("bridged", input.uplink_bridged);
	write_target(json, "target", input.uplink_target);
	json.end_object();

	json.key("self");
	if (input.self) {
		write_node(json, *input.self, input.al_mac);
	} else {
		json.null();
	}

	json.key("agent");
	if (input.agent) {
		json.begin_object().field("state", name(input.agent->state));
		mac_or_null(json, "controller", input.agent->controller);
		mac_or_null(json, "bound_to", config.controller);
		json.field("reachable", input.agent->controller_reachable).field("problem", input.agent->problem);
		json.key("controllers").begin_array();
		for (const auto& heard : input.agent->controllers) json.begin_object().field("al_mac", heard.al_mac).field("name", heard.name).end_object();
		json.end_array().key("uplinks").begin_object();
		for (const auto& [band, target] : input.agent->uplinks) write_target(json, name(band), target);
		json.end_object().end_object();
	} else {
		json.null();
	}

	json.key("networks").begin_array();
	for (const auto& bss : input.networks) {
		json.begin_object().field("ssid", bss.ssid).field("security", name(bss.security));
		json.field("fronthaul", bss.fronthaul).field("backhaul", bss.backhaul).end_object();
	}
	json.end_array().key("approved").begin_array();
	for (const auto& mac : config.approved) json.mac(mac);
	json.end_array().key("nodes").begin_array();
	for (const auto& node : input.nodes) write_node(json, node, input.al_mac);
	json.end_array();

	const auto& s = config.steering;
	json.key("steering").begin_object().field("enabled", s.enabled).field("dry_run", s.dry_run);
	json.field("band_steering", s.bands);
	json.field("weak_dbm", s.weak_dbm).field("better_by_db", s.better_by_db);
	json.field("weak_for", std::int64_t{s.weak_for.count()}).field("quiet_time", std::int64_t{s.quiet_time.count()});
	json.key("log").begin_array();
	for (const auto& record : input.steering_log) {
		json.begin_object().field("seconds_ago", std::int64_t{record.seconds_ago}).field("station", record.station);
		json.field("from", record.from).field("to", record.to).field("result", record.result).end_object();
	}
	json.end_array().end_object().end_object();
	return json.take();
}

}  // namespace mesh::platform

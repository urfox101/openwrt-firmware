#include "platform/config.hpp"

#include <algorithm>
#include <charconv>

#include "platform/control_protocol.hpp"

namespace mesh::platform {
namespace {

bool same_steering(const SteeringSettings& a, const SteeringSettings& b) {
	return a.enabled == b.enabled && a.dry_run == b.dry_run && a.bands == b.bands && a.weak_dbm == b.weak_dbm && a.better_by_db == b.better_by_db &&
	       a.weak_for == b.weak_for && a.quiet_time == b.quiet_time;
}

std::optional<Band> parse_band(std::string_view text) {
	if (text == "2g") return Band::ghz2;
	if (text == "5g") return Band::ghz5;
	return std::nullopt;
}

int number_or(const UciSection& section, std::string_view option, int fallback) {
	const std::string text{section.get(option)};
	int value{0};
	const char* const end{text.data() + text.size()};
	const auto [rest, error] = std::from_chars(text.data(), end, value);
	return !text.empty() && error == std::errc{} && rest == end ? value : fallback;
}

// Says what is wrong, empty when the network can be shared.
std::string read_network(const UciSection& section, BssConfig& bss) {
	bss.ssid = section.get("ssid");
	bss.key = section.get("key");
	if (bss.ssid.empty() || bss.ssid.size() > 32) return "網路名稱的長度必須是 1 到 32 位元組";
	bss.fronthaul = section.flag("fronthaul", true);
	bss.backhaul = section.flag("backhaul", false);
	if (!bss.fronthaul && !bss.backhaul) return "fronthaul 與 backhaul 不能都關閉";
	const auto security = security_from_uci(section.get("encryption", "none"));
	if (!security) return "只能分享使用 WPA2 或 WPA3 密碼的 Wi-Fi";
	bss.security = *security;
	if (!usable(bss)) return "Wi-Fi 名稱或密碼的長度或字元不符合規定";
	return {};
}

void set(std::string& out, std::string_view what, std::string_view value) {
	const auto quoted = uci_quote(value);
	if (quoted) out.append("set meshd.").append(what).append("=").append(*quoted).append("\n");
}

}  // namespace

bool Config::operator==(const Config& o) const {
	return enabled == o.enabled && role == o.role && approved == o.approved && controller == o.controller && al_mac == o.al_mac && wpa3 == o.wpa3 &&
	       uplink == o.uplink && uplink_band == o.uplink_band && uplink_on_demand == o.uplink_on_demand && same_steering(steering, o.steering) &&
	       networks == o.networks;
}

bool same_saved_state(const Config& a, const Config& b) {
	return a.enabled == b.enabled && a.approved == b.approved && a.controller == b.controller && same_steering(a.steering, b.steering);
}

ConfigResult read_config(const UciPackage& package) {
	ConfigResult result;
	auto& config = result.config;
	if (const auto* main = package.find("main")) {
		config.enabled = main->flag("enabled", false);
		const std::string role{main->get("role", "auto")};
		if (role == "controller") {
			config.role = Role::controller;
		} else if (role == "agent") {
			config.role = Role::agent;
		} else if (role != "auto") {
			result.problems.emplace_back("設定的角色不明，改用自動");
		}
		for (const auto& text : main->list("approved")) {
			const auto mac = parse_device_mac(text);
			if (!mac) {
				result.problems.emplace_back("核准清單中有無效的位址，已略過");
			} else if (config.approved.size() < kMaxApproved && std::ranges::find(config.approved, *mac) == config.approved.end()) {
				config.approved.push_back(*mac);
			}
		}
		config.controller = parse_device_mac(main->get("controller"));
		config.al_mac = parse_device_mac(main->get("al_mac"));
		config.wpa3 = main->flag("wpa3", true);
	}
	if (const auto* uplink = package.find("uplink")) {
		config.uplink = uplink->flag("enabled", false);
		config.uplink_on_demand = uplink->flag("on_demand", true);
		if (const auto band = parse_band(uplink->get("band", "5g"))) {
			config.uplink_band = *band;
		} else {
			result.problems.emplace_back("無線回程的頻段不明，改用 5 GHz");
		}
	}
	if (const auto* steering = package.find("steering")) {
		SteeringSettings s;
		s.enabled = steering->flag("enabled", s.enabled);
		s.dry_run = steering->flag("dry_run", s.dry_run);
		s.bands = steering->flag("band_steering", s.bands);
		s.weak_dbm = number_or(*steering, "weak_dbm", s.weak_dbm);
		s.better_by_db = number_or(*steering, "better_by_db", s.better_by_db);
		s.weak_for = std::chrono::seconds{number_or(*steering, "weak_for", static_cast<int>(s.weak_for.count()))};
		s.quiet_time = std::chrono::seconds{number_or(*steering, "quiet_time", static_cast<int>(s.quiet_time.count()))};
		if (steering_in_range(s)) {
			config.steering = s;
		} else {
			result.problems.emplace_back("漫遊引導的數值超出範圍，改用預設值並停用");
		}
	}
	for (const auto& section : package.sections) {
		if (section.type != "network" || config.networks.size() >= kMaxNetworks) continue;
		BssConfig bss;
		if (const std::string problem{read_network(section, bss)}; !problem.empty()) {
			result.problems.push_back("自訂網路無法使用：" + problem);
			continue;
		}
		config.networks.push_back(std::move(bss));
	}
	return result;
}

std::string save_commands(const Config& before, const Config& after) {
	if (same_saved_state(before, after)) return {};
	std::string out;
	set(out, "main", "meshd");
	if (before.enabled != after.enabled) set(out, "main.enabled", after.enabled ? "1" : "0");
	if (before.approved != after.approved) {
		if (!before.approved.empty()) out += "delete meshd.main.approved\n";
		for (const auto& mac : after.approved) out += "add_list meshd.main.approved='" + mac.str() + "'\n";
	}
	if (before.controller != after.controller) {
		if (after.controller) {
			set(out, "main.controller", after.controller->str());
		} else {
			out += "delete meshd.main.controller\n";
		}
	}
	if (!same_steering(before.steering, after.steering)) {
		const auto& s = after.steering;
		set(out, "steering", "steering");
		set(out, "steering.enabled", s.enabled ? "1" : "0");
		set(out, "steering.dry_run", s.dry_run ? "1" : "0");
		set(out, "steering.band_steering", s.bands ? "1" : "0");
		set(out, "steering.weak_dbm", std::to_string(s.weak_dbm));
		set(out, "steering.better_by_db", std::to_string(s.better_by_db));
		set(out, "steering.weak_for", std::to_string(s.weak_for.count()));
		set(out, "steering.quiet_time", std::to_string(s.quiet_time.count()));
	}
	return out + "commit meshd\n";
}

MacAddr derive_al_mac(const MacAddr& bridge) {
	MacAddr mac{bridge};
	mac.octets[0] = static_cast<std::uint8_t>((mac.octets[0] | 0x02U) & 0xFEU);
	mac.octets[1] ^= 0x19U;
	mac.octets[2] ^= 0x05U;
	return mac;
}

std::optional<Security> security_from_uci(std::string_view encryption) {
	const auto mode = encryption.substr(0, encryption.find('+'));
	if (mode == "psk2") return Security::wpa2;
	if (mode == "sae-mixed") return Security::wpa2_wpa3;
	if (mode == "sae") return Security::wpa3;
	return std::nullopt;
}

LocalNetworks read_local_networks(const UciPackage& wireless) {
	LocalNetworks result;
	for (const auto& section : wireless.sections) {
		if (section.type != "wifi-iface" || section.get("mode") != "ap" || section.flag("disabled", false)) continue;
		if (section.name.starts_with("meshd_") || section.name.starts_with("guest")) continue;
		const auto networks = section.list("network");
		if (std::ranges::find(networks, "lan") == networks.end()) continue;
		const auto* device = wireless.find(section.get("device"));
		if (device == nullptr || device->type != "wifi-device" || device->flag("disabled", false)) continue;
		const auto band = parse_band(device->get("band"));
		if (!band || result.networks.size() >= kMaxNetworks) continue;
		LocalNetwork network{device->name, *band, {}};
		if (const std::string problem{read_network(section, network.bss)}; !problem.empty()) {
			result.problems.push_back("無線電 " + device->name + " 的 Wi-Fi 無法分享：" + problem);
			continue;
		}
		result.networks.push_back(std::move(network));
	}
	return result;
}

std::vector<BssConfig> networks_to_share(const Config& config, const LocalNetworks& local, const std::optional<BssConfig>& backhaul) {
	std::vector<BssConfig> result;
	const auto add = [&result](const BssConfig& bss) {
		if (std::ranges::find(result, bss.ssid, &BssConfig::ssid) == result.end()) result.push_back(bss);
	};
	if (config.networks.empty()) {
		for (const auto& network : local.networks) add(network.bss);
	} else {
		std::ranges::for_each(config.networks, add);
	}
	// Wi-Fi switched off here does not mean that it should end everywhere.
	if (result.empty() || !config.uplink || !backhaul) return result;
	// Only one can be joined, and only this unit's own one is on the air here.
	std::erase_if(result, [](const BssConfig& bss) { return !bss.fronthaul; });
	for (auto& bss : result) bss.backhaul = false;
	result.push_back(*backhaul);
	return result;
}

bool repeater_active(const UciPackage& wireless) {
	const auto* section = wireless.find("repeater");
	return section != nullptr && section->get("mode") == "sta" && !section->flag("disabled", false);
}

bool has_uplink_section(const UciPackage& wireless) { return wireless.find("meshd_uplink") != nullptr; }

std::optional<UplinkTarget> configured_target(const UciPackage& wireless, Band band) {
	const auto* section = wireless.find("meshd_uplink");
	if (section == nullptr || section->flag("disabled", false)) return std::nullopt;
	const auto* device = wireless.find(section->get("device"));
	const auto bssid = parse_device_mac(section->get("bssid"));
	if (device == nullptr || parse_band(device->get("band")) != band || !bssid) return std::nullopt;
	const int channel{number_or(*device, "channel", 0)};  // "auto" is not a number
	if (channel < 1 || channel > 255) return std::nullopt;
	return UplinkTarget{*bssid, static_cast<std::uint8_t>(channel)};
}

std::optional<SavedUplink> read_saved_uplink(const UciPackage& wireless, std::string_view target) {
	const auto* section = wireless.find("meshd_uplink");
	if (section == nullptr || section->get("mode") != "sta" || section->flag("disabled", false)) return std::nullopt;
	const auto* device = wireless.find(section->get("device"));
	const auto band = device == nullptr ? std::nullopt : parse_band(device->get("band"));
	SavedUplink uplink;
	if (!band || !read_network(*section, uplink.backhaul).empty()) return std::nullopt;
	const auto access_point = parse_target(target, *band);
	if (!access_point) return std::nullopt;
	uplink.band = *band;
	uplink.target = *access_point;
	uplink.backhaul.fronthaul = false;
	uplink.backhaul.backhaul = true;
	return uplink;
}

}  // namespace mesh::platform

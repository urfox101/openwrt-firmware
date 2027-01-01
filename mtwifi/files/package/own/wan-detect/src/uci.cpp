#include "uci.hpp"

#include <algorithm>

namespace wandetect {
namespace {

bool contains(const std::vector<std::string>& list, std::string_view value) { return std::find(list.begin(), list.end(), value) != list.end(); }

// "lan1.10" for a device, "lan1:t" in a bridge-vlan section.
bool is_vlan_of(std::string_view name, std::string_view jack) {
	return name.size() > jack.size() && name.starts_with(jack) && (name[jack.size()] == '.' || name[jack.size()] == ':');
}

// VLANs of the page "switch": portvland gives them to the ports whenever one joins
// the bridge, so jacks may come and go.
constexpr std::string_view kPortVlan{"portvlan"};

bool is_port_vlan(const UciPackage& network, std::string_view device) {
	constexpr std::string_view prefix{"br-lan."};
	if (!device.starts_with(prefix)) return false;
	device.remove_prefix(prefix.size());
	return std::any_of(network.begin(), network.end(), [&](const UciSection& section) { return section.type == kPortVlan && section.get("vid") == device; });
}

// What is plugged in there belongs to a VLAN, such as a camera.
bool untagged_in_vlan(const UciPackage& network, const std::string& jack) {
	return std::any_of(network.begin(), network.end(), [&](const UciSection& section) {
		return section.type == kPortVlan && section.get("disabled") != "1" && contains(section.words("ports"), jack + ":u");
	});
}

bool is_lan_bridge(const UciSection& section) { return section.type == "device" && section.get("name") == kLanBridge; }

bool plain_name(std::string_view name) {
	constexpr std::string_view allowed{"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._:@*-"};
	return !name.empty() && name.find_first_not_of(allowed) == std::string_view::npos;
}

// Why this jack cannot simply change sides, apart from its use by the LAN bridge
// and by wan and wan6. Empty when it can.
std::string other_use(const UciPackage& network, std::string_view jack) {
	const std::string name{jack};
	for (const auto& section : network) {
		if (section.type == kPortVlan) continue;
		for (const auto& [option, values] : section.options) {
			for (const auto& word : section.words(option)) {
				if (is_vlan_of(word, jack)) return std::string{name}.append(" is used with a VLAN (").append(word).append(")");
			}
		}
		if (section.type == "bridge-vlan" && contains(section.words("ports"), jack)) return name + " belongs to a bridge VLAN";
		if (section.type == "device" && !is_lan_bridge(section)) {
			if (contains(section.words("ports"), jack)) return name + " belongs to the bridge " + std::string{section.get("name")};
			if (contains(section.words("ifname"), jack)) return name + " carries the device " + std::string{section.get("name")};
		}
		if (section.type == "interface" && section.id != "wan" && section.id != "wan6" &&
		    (contains(section.words("device"), jack) || contains(section.words("ifname"), jack))) {
			return name + " is used by the network " + section.id;
		}
	}
	return {};
}

}  // namespace

std::string_view UciSection::get(std::string_view option) const {
	const auto found = options.find(option);
	return found == options.end() || found->second.empty() ? std::string_view{} : std::string_view{found->second.front()};
}

std::vector<std::string> UciSection::words(std::string_view option) const {
	std::vector<std::string> out;
	const auto found = options.find(option);
	if (found == options.end()) return out;
	for (const auto& value : found->second) {
		std::size_t at{0};
		while ((at = value.find_first_not_of(" \t\n", at)) != std::string::npos) {
			const std::size_t end{std::min(value.find_first_of(" \t\n", at), value.size())};
			out.push_back(value.substr(at, end - at));
			at = end;
		}
	}
	return out;
}

std::optional<UciPackage> parse_uci_show(std::string_view text, std::string_view package) {
	UciPackage result;
	std::size_t at{0};
	while (at < text.size()) {
		if (text[at] == '\n') {
			++at;
			continue;
		}
		const std::size_t equals{text.find('=', at)};
		if (equals == std::string_view::npos) return std::nullopt;
		std::string_view path{text.substr(at, equals - at)};
		if (!path.starts_with(package) || path.size() <= package.size() + 1 || path[package.size()] != '.') return std::nullopt;
		path.remove_prefix(package.size() + 1);
		at = equals + 1;

		const std::size_t dot{path.find('.')};
		if (dot == std::string_view::npos) {
			const std::size_t end{std::min(text.find('\n', at), text.size())};
			result.push_back({std::string{path}, std::string{text.substr(at, end - at)}, {}});
			at = end;
			continue;
		}
		if (result.empty() || result.back().id != path.substr(0, dot)) return std::nullopt;
		std::vector<std::string> values;
		while (at < text.size() && text[at] == '\'') {
			std::string value;
			for (;;) {
				const std::size_t end{text.find('\'', at + 1)};
				if (end == std::string_view::npos) return std::nullopt;
				value += text.substr(at + 1, end - at - 1);
				at = end + 1;
				if (!text.substr(at).starts_with("\\''")) break;
				value.push_back('\'');  // '\'' stands for one quote
				at += 2;
			}
			values.push_back(std::move(value));
			if (at < text.size() && text[at] == ' ') ++at;
		}
		if (values.empty() || (at < text.size() && text[at] != '\n')) return std::nullopt;
		result.back().options.insert_or_assign(std::string{path.substr(dot + 1)}, std::move(values));
	}
	return result;
}

const UciSection* find_section(const UciPackage& package, std::string_view id) {
	const auto found = std::find_if(package.begin(), package.end(), [&](const UciSection& section) { return section.id == id; });
	return found == package.end() ? nullptr : &*found;
}

std::string wan_jack(const UciPackage& network) {
	const UciSection* const wan{find_section(network, "wan")};
	if (wan == nullptr || wan->type != "interface") return {};
	const std::string_view device{wan->get("device").empty() ? wan->get("ifname") : wan->get("device")};
	return is_jack(device) ? std::string{device} : std::string{};
}

std::string separate_wan_jack(const UciPackage& network) {
	std::string jack{wan_jack(network)};
	for (const auto& section : network) {
		if (is_lan_bridge(section) && contains(section.words("ports"), jack)) return {};
	}
	return jack;
}

AssignPlan plan_assign(const UciPackage& network, const UciPackage& system, std::string_view jack, std::span<const std::string> present) {
	AssignPlan plan;
	const auto refuse = [](std::string reason) {
		AssignPlan refused;
		refused.error = std::move(reason);
		return refused;
	};
	const std::string name{jack};
	if (!is_jack(jack) || std::find(present.begin(), present.end(), name) == present.end()) return refuse("not an Ethernet port of this device");

	const UciSection* bridge{nullptr};
	for (const auto& section : network) {
		if (!is_lan_bridge(section)) continue;
		if (bridge != nullptr) return refuse("br-lan is defined more than once");
		bridge = &section;
	}
	if (bridge == nullptr) return refuse("br-lan is not defined");

	const std::string old_jack{wan_jack(network)};
	const UciSection* const wan{find_section(network, "wan")};
	if (wan != nullptr && wan->type == "interface") {
		plan.has_wan = true;
		const std::string_view device{wan->get("device").empty() ? wan->get("ifname") : wan->get("device")};
		if (device != name) {
			for (const auto other : kJacks) {
				if (is_vlan_of(device, other)) return refuse("the WAN uses a VLAN (" + std::string{device} + ")");
			}
			for (const auto& section : network) {
				if (section.type != "device" || device.empty() || section.get("name") != device) continue;
				// A bridge, or a VLAN or macvlan with a name of its own.
				if (section.get("type") == "bridge" || !section.get("ifname").empty()) return refuse("the WAN is the device " + std::string{device});
			}
			plan.network.push_back({"wan", "device", {name}});
		}
		const UciSection* const wan6{find_section(network, "wan6")};
		if (wan6 != nullptr && wan6->type == "interface") {
			// "@wan" and the like follow by themselves, and so does what is not ours.
			const std::string_view device6{wan6->get("device").empty() ? wan6->get("ifname") : wan6->get("device")};
			if (device6 != name && (device6.empty() || device6 == device || is_jack(device6))) plan.network.push_back({"wan6", "device", {name}});
		}
	}

	const std::vector<std::string> before{bridge->words("ports")};
	std::vector<std::string> after;
	std::copy_if(before.begin(), before.end(), std::back_inserter(after), [&](const std::string& port) { return port != name; });
	std::vector<std::string> moving{name};
	for (const auto& other : present) {
		if (other == jack || contains(before, other)) continue;
		// A jack that the user has given to another network stays there.
		if (other != old_jack && !other_use(network, other).empty()) continue;
		after.emplace_back(other);
		moving.emplace_back(other);
	}
	if (after.empty()) return refuse("br-lan would have no port left");
	if (after != before) plan.network.push_back({bridge->id, "ports", after, true, bridge->options.contains("ports")});

	// What was plugged in at the new WAN jack, such as an access point with VLANs, can
	// move to the old one. Hence the tags change places as well.
	if (plan.has_wan && !old_jack.empty() && old_jack != name) {
		for (const auto& section : network) {
			auto members = section.words("ports");
			const auto tag = std::find(members.begin(), members.end(), name + ":t");
			if (section.type != kPortVlan || tag == members.end() || contains(members, old_jack + ":t") || contains(members, old_jack + ":u")) continue;
			*tag = old_jack + ":t";
			plan.network.push_back({section.id, "ports", members, true, true});
		}
	}

	if (!plan.network.empty()) {
		if (untagged_in_vlan(network, name)) return refuse(name + " belongs to a VLAN");
		for (const auto& moved : moving) {
			if (auto reason = other_use(network, moved); !reason.empty()) return refuse(std::move(reason));
		}
		for (const auto& section : network) {
			if (section.type == "bridge-vlan" && section.get("device") == kLanBridge) return refuse("br-lan uses VLAN filtering");
			if (section.type == "device" && section.get("name").starts_with("br-lan.") && !is_port_vlan(network, section.get("name"))) return refuse("br-lan is used with a VLAN");
			for (const auto& word : section.words("device")) {
				if (word.starts_with("br-lan.") && !is_port_vlan(network, word)) return refuse("br-lan is used with a VLAN");
			}
		}
		if (!std::all_of(after.begin(), after.end(), plain_name)) return refuse("br-lan has a port with an unusual name");
	}

	const UciSection* const led{find_section(system, "led_wan")};
	if (led != nullptr && led->type == "led" && led->get("dev") != name) plan.system.push_back({"led_wan", "dev", {name}});
	return plan;
}

UciPackage apply(UciPackage package, const std::vector<UciEdit>& edits) {
	for (const auto& edit : edits) {
		for (auto& section : package) {
			if (section.id == edit.section) section.options.insert_or_assign(edit.option, edit.values);
		}
	}
	return package;
}

std::string batch_text(std::string_view package, const std::vector<UciEdit>& edits) {
	std::string out;
	for (const auto& edit : edits) {
		const std::string path{std::string{package} + "." + edit.section + "." + edit.option};
		if (!edit.list) {
			out += "set " + path + "='" + edit.values.front() + "'\n";
			continue;
		}
		if (edit.replaces) out += "delete " + path + "\n";
		for (const auto& value : edit.values) out.append("add_list ").append(path).append("='").append(value).append("'\n");
	}
	return out;
}

}  // namespace wandetect

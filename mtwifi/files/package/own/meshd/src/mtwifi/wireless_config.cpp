#include "wireless_config.hpp"

#include <algorithm>

namespace mesh::mtwifi {
namespace {

constexpr std::size_t kMaxFile{256 * 1024};
constexpr std::string_view kOwnPrefix{"meshd_"};

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

bool valid_name(std::string_view name) {
	return !name.empty() &&
	       std::all_of(name.begin(), name.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; });
}

// Splits a uci file into the words of one line at a time. Quoted words may
// contain line breaks, and quoted and bare parts may be joined.
class Lexer {
public:
	explicit Lexer(std::string_view text) : text_{text} {}
	[[nodiscard]] bool done() const { return position_ >= text_.size(); }
	[[nodiscard]] bool ok() const { return ok_; }

	std::vector<std::string> line() {
		std::vector<std::string> words;
		while (!done()) {
			const char c{text_[position_]};
			if (c == '\n' || c == ';') {
				++position_;
				break;
			}
			if (is_space(c)) {
				++position_;
			} else if (c == '#') {
				position_ = std::min(text_.find('\n', position_), text_.size());
			} else {
				words.push_back(word());
			}
		}
		return words;
	}

private:
	std::string word() {
		std::string out;
		char quote{0};
		for (; !done(); ++position_) {
			const char c{text_[position_]};
			if (quote == '\'') {
				if (c == '\'')
					quote = 0;
				else
					out += c;
			} else if (c == '\\') {
				if (++position_ >= text_.size()) break;
				if (text_[position_] != '\n') out += text_[position_];
			} else if (quote == '"') {
				if (c == '"')
					quote = 0;
				else
					out += c;
			} else if (c == '\'' || c == '"') {
				quote = c;
			} else if (is_space(c) || c == '\n' || c == ';' || c == '#') {
				return out;
			} else {
				out += c;
			}
		}
		if (quote != 0) ok_ = false;
		return out;
	}

	std::string_view text_;
	std::size_t position_{0};
	bool ok_{true};
};

std::string quoted(std::string_view value) {
	std::string out{"'"};
	for (const char c : value) {
		if (c == '\'')
			out += "'\\''";
		else
			out += c;
	}
	return out + "'";
}

bool has_word(const std::vector<std::string>* values, std::string_view word) {
	if (values == nullptr) return false;
	for (std::string_view value : *values) {
		while (!value.empty()) {
			const auto end = std::min(value.find(' '), value.size());
			if (value.substr(0, end) == word) return true;
			value.remove_prefix(std::min(end + 1, value.size()));
		}
	}
	return false;
}

std::optional<Security> security_of(std::string_view encryption) {
	if (encryption == "sae") return Security::wpa3;
	if (encryption == "sae-mixed") return Security::wpa2_wpa3;
	if (encryption == "psk2" || encryption == "psk2+ccmp" || encryption == "psk2+aes") return Security::wpa2;
	return std::nullopt;
}

std::string_view encryption_name(Security security) {
	switch (security) {
		case Security::wpa3:
			return "sae";
		case Security::wpa2_wpa3:
			return "sae-mixed";
		case Security::wpa2:
			break;
	}
	return "psk2";
}

// The option of hostapd with the same meaning: 1 backhaul, 2 fronthaul, 3 both.
// mt_wifi does not look at it, we read it back after a restart.
std::string_view role_name(const BssConfig& network) { return network.backhaul ? (network.fronthaul ? "3" : "1") : "2"; }

bool is_own(const Section& section) { return section.id.starts_with(kOwnPrefix) && section.id != kUplinkSection; }
bool is_access_point(const Section& section, std::string_view radio) {
	return section.type == "wifi-iface" && section.get("device") == radio && section.get("mode") == "ap";
}
bool in_lan(const Section& section) { return has_word(section.find("network"), "lan"); }

BssConfig network_of(const Section& section) {
	BssConfig network;
	network.ssid = section.get("ssid");
	network.security = security_of(section.get("encryption")).value_or(Security::wpa2);
	network.key = section.get("key");
	const auto role = section.get("multi_ap");
	network.backhaul = role == "1" || role == "3";
	network.fronthaul = role != "1";
	return network;
}

// Collects the commands for one section and leaves out what is already so.
class SectionEditor {
public:
	SectionEditor(Plan& plan, const Section* section, const std::string& id) : plan_{plan}, section_{section}, prefix_{"wireless." + id} {
		if (section_ == nullptr) {
			plan_.commands += "set " + prefix_ + "=wifi-iface\n";
			plan_.reload = true;
		}
	}

	void set(std::string_view option, std::string_view value, bool reload = true) {
		const auto* present = section_ != nullptr ? section_->find(option) : nullptr;
		if (present != nullptr && present->size() == 1 && present->front() == value) return;
		plan_.commands += "set " + prefix_ + "." + std::string{option} + "=" + quoted(value) + "\n";
		plan_.reload = plan_.reload || reload;
	}

	void remove(std::string_view option, bool reload = true) {
		if (section_ == nullptr || section_->find(option) == nullptr) return;
		plan_.commands += "delete " + prefix_ + "." + std::string{option} + "\n";
		plan_.reload = plan_.reload || reload;
	}

	void enable() {
		if (section_ == nullptr || !section_->enabled()) set("disabled", "0");
	}

	void credentials(const BssConfig& network, Security security) {
		set("ssid", network.ssid);
		if (section_ == nullptr || security_of(section_->get("encryption")) != security) set("encryption", encryption_name(security));
		set("key", network.key);
	}

private:
	Plan& plan_;
	const Section* section_;
	std::string prefix_;
};

void switch_off(Plan& plan, const Section& section) {
	if (section.enabled()) SectionEditor{plan, &section, section.id}.set("disabled", "1");
}

std::uint8_t channel_number(std::string_view text) {
	unsigned value{0};
	if (text.empty() || text.size() > 3 || text.find_first_not_of("0123456789") != std::string_view::npos) return 0;
	for (const char c : text) value = value * 10 + static_cast<unsigned>(c - '0');
	return value > 255 ? std::uint8_t{0} : static_cast<std::uint8_t>(value);
}

// Option of the uplink's section: the channel we set and the one from before, such
// as "44 auto". When the radio has neither, the user has changed it meanwhile.
constexpr std::string_view kChannelNote{"meshd_channel"};
constexpr std::string_view kNoChannel{"default"};

std::string channel_option(const Section& radio) { return radio.find("channel") != nullptr ? radio.get("channel") : std::string{kNoChannel}; }

std::optional<std::string> earlier_channel(const WirelessConfig& config, const Section& radio) {
	const auto* uplink = config.section(kUplinkSection);
	if (uplink == nullptr || uplink->get("device") != radio.id) return std::nullopt;
	const auto note = uplink->get(kChannelNote);
	const auto space = note.find(' ');
	if (space == std::string::npos || note.substr(0, space) != channel_option(radio)) return std::nullopt;
	return note.substr(space + 1);
}

void release_channel(Plan& plan, const WirelessConfig& config) {
	const auto* uplink = config.section(kUplinkSection);
	const auto* radio = uplink != nullptr ? config.section(uplink->get("device")) : nullptr;
	const auto earlier = radio != nullptr ? earlier_channel(config, *radio) : std::nullopt;
	if (!earlier) return;
	SectionEditor editor{plan, radio, radio->id};
	if (*earlier == kNoChannel) {
		editor.remove("channel");
	} else {
		editor.set("channel", *earlier);
	}
}

void finish(Plan& plan) {
	if (!plan.commands.empty()) plan.commands += "commit wireless\n";
}

Plan failed(std::string error) { return {{}, false, false, std::move(error)}; }

void plan_radio(Plan& plan, const WirelessConfig& config, const std::string& radio, const std::vector<BssConfig>& networks) {
	std::vector<BssConfig> rest{networks};
	const auto* users = config.main_section(radio);
	const auto first = std::find_if(rest.begin(), rest.end(), [](const auto& network) { return network.fronthaul; });
	if (first != rest.end()) {
		if (users == nullptr) {
			plan = failed("找不到 " + radio + " 的主要 Wi-Fi，設定沒有變更。");
			return;
		}
		SectionEditor main{plan, users, users->id};
		const auto before = plan.commands.size();
		main.credentials(*first, first->security);
		main.enable();
		plan.changes_main = plan.changes_main || plan.commands.size() != before;
		if (first->backhaul || users->find("multi_ap") != nullptr) main.set("multi_ap", role_name(*first), false);
		rest.erase(first);
	} else if (users != nullptr) {
		SectionEditor{plan, users, users->id}.remove("multi_ap", false);
	}
	std::size_t number{1};
	for (const auto& network : rest) {
		const auto id = std::string{kOwnPrefix} + radio + "_" + std::to_string(number++);
		SectionEditor extra{plan, config.section(id), id};
		extra.set("device", radio);
		extra.set("mode", "ap");
		extra.set("network", "lan");
		extra.credentials(network, network.security);
		extra.set("hidden", network.fronthaul ? "0" : "1");
		extra.set("isolate", "0");
		extra.set("multi_ap", role_name(network), false);
		extra.enable();
	}
	// The others are kept but switched off: a changed number of networks makes the
	// driver scripts unload the whole module.
	const auto unused = [&](const Section& section) {
		const auto prefix = std::string{kOwnPrefix} + radio + "_";
		if (!is_own(section) || !section.id.starts_with(prefix)) return false;
		const auto digits = section.id.substr(prefix.size());
		for (std::size_t used{1}; used < number; ++used) {
			if (digits == std::to_string(used)) return false;
		}
		return true;
	};
	for (const auto& section : config.sections()) {
		if (unused(section)) switch_off(plan, section);
	}
}

}  // namespace

const std::vector<std::string>* Section::find(std::string_view option) const {
	const auto found = std::find_if(options.begin(), options.end(), [&](const auto& entry) { return entry.first == option; });
	return found == options.end() ? nullptr : &found->second;
}

std::string Section::get(std::string_view option) const {
	const auto* values = find(option);
	return values == nullptr || values->empty() ? std::string{} : values->front();
}

bool Section::enabled() const {
	const auto value = get("disabled");
	return value != "1" && value != "on" && value != "true" && value != "yes" && value != "enabled";
}

std::optional<WirelessConfig> WirelessConfig::parse(std::string_view text) {
	if (text.size() > kMaxFile || text.find('\0') != std::string_view::npos) return std::nullopt;
	WirelessConfig config;
	std::map<std::string, std::size_t> count;
	Lexer lexer{text};
	while (!lexer.done()) {
		auto words = lexer.line();
		if (!lexer.ok()) return std::nullopt;
		if (words.empty()) continue;
		if (words[0] == "config" && (words.size() == 2 || words.size() == 3)) {
			const auto number = count[words[1]]++;
			auto id = words.size() == 3 ? words[2] : "@" + words[1] + "[" + std::to_string(number) + "]";
			if (!config.sections_.empty() && config.section(id) != nullptr) return std::nullopt;
			config.sections_.push_back({words[1], std::move(id), {}});
		} else if ((words[0] == "option" || words[0] == "list") && words.size() == 3 && !config.sections_.empty()) {
			auto& options = config.sections_.back().options;
			auto found = std::find_if(options.begin(), options.end(), [&](const auto& entry) { return entry.first == words[1]; });
			if (found == options.end()) found = options.insert(options.end(), {words[1], {}});
			if (words[0] == "option") found->second.clear();
			found->second.push_back(std::move(words[2]));
		} else if (words[0] != "package") {
			return std::nullopt;
		}
	}
	return config;
}

const Section* WirelessConfig::section(std::string_view id) const {
	const auto found = std::find_if(sections_.begin(), sections_.end(), [&](const auto& section) { return section.id == id; });
	return found == sections_.end() ? nullptr : &*found;
}

std::vector<WirelessConfig::Radio> WirelessConfig::radios() const {
	std::vector<Radio> out;
	for (const auto& section : sections_) {
		const auto band = section.get("band");
		if (section.type != "wifi-device" || section.get("type") != "mtwifi" || !valid_name(section.id) || (band != "2g" && band != "5g")) continue;
		out.push_back({section.id, band == "5g" ? Band::ghz5 : Band::ghz2, section.enabled()});
	}
	return out;
}

const Section* WirelessConfig::main_section(std::string_view radio) const {
	const Section* first{nullptr};
	for (const auto& section : sections_) {
		if (!is_access_point(section, radio) || !in_lan(section) || section.id.starts_with(kOwnPrefix) || section.id.starts_with("guest")) continue;
		if (section.enabled()) return &section;
		if (first == nullptr) first = &section;
	}
	return first;
}

std::vector<WirelessConfig::AccessPoint> WirelessConfig::access_points() const {
	std::vector<AccessPoint> out;
	for (const auto& radio : radios()) {
		if (!radio.enabled) continue;
		const auto* main = main_section(radio.name);
		std::size_t index{0};
		for (const auto& section : sections_) {
			if (!is_access_point(section, radio.name)) continue;
			const auto number = index++;
			if (!section.enabled() || !in_lan(section) || section.id.starts_with("guest")) continue;
			out.push_back({radio.name, radio.band, interface_name(radio.band, false, number), section.id, &section == main, network_of(section)});
		}
	}
	return out;
}

bool WirelessConfig::repeater_enabled() const {
	const auto* repeater = section("repeater");
	return repeater != nullptr && repeater->get("mode") == "sta" && repeater->enabled();
}

std::optional<WirelessConfig::Uplink> WirelessConfig::uplink() const {
	const auto* found = section(kUplinkSection);
	if (found == nullptr || !found->enabled() || found->get("mode") != "sta") return std::nullopt;
	const auto bssid = MacAddr::parse(found->get("bssid"));
	if (!bssid || bssid->is_zero() || bssid->is_multicast()) return std::nullopt;
	for (const auto& radio : radios()) {
		if (!radio.enabled || radio.name != found->get("device")) continue;
		return Uplink{radio.band, {*bssid, channel_number(section(radio.name)->get("channel"))}, network_of(*found)};
	}
	return std::nullopt;
}

bool usable_uplink_channel(Band band, std::uint8_t channel) {
	return op_class_20mhz(channel) != 0 && (channel > 14) == (band == Band::ghz5) && (channel < 52 || channel > 144);
}

Plan plan_networks(const WirelessConfig& config, const std::map<std::string, std::vector<BssConfig>>& networks) {
	Plan plan;
	const auto radios = config.radios();
	for (const auto& [radio, wanted] : networks) {
		if (std::none_of(radios.begin(), radios.end(), [&](const auto& known) { return known.name == radio; })) return failed("設定檔裡沒有這個無線電。");
		if (wanted.size() > kMaxNetworks || !std::all_of(wanted.begin(), wanted.end(), usable)) return failed("收到的 Wi-Fi 設定不能使用，設定沒有變更。");
		plan_radio(plan, config, radio, wanted);
		if (!plan.error.empty()) return plan;
	}
	finish(plan);
	return plan;
}

Plan plan_uplink(const WirelessConfig& config, const std::optional<UplinkWish>& wish) {
	Plan plan;
	const auto* section = config.section(kUplinkSection);
	if (!wish) {
		if (section != nullptr) {
			release_channel(plan, config);
			// Switched off is not enough: the driver scripts would still take it
			// instead of the one of the repeater mode.
			plan.commands += "delete wireless." + section->id + "\n";
			plan.reload = plan.reload || section->enabled() || config.repeater_enabled();
		}
		finish(plan);
		return plan;
	}
	if (config.repeater_enabled()) return failed("中繼模式已啟用，請先關閉它再使用 Mesh 的無線回程。");
	if (!usable(wish->backhaul)) return failed("無線回程的設定不能使用。");
	if (wish->backhaul.security == Security::wpa3) return failed("無線回程的網路只接受 WPA3，這台裝置的無線回程只能使用 WPA2。");
	const auto& target = wish->target;
	if (target.bssid.is_zero() || target.bssid.is_multicast()) return failed("無線回程沒有指定要連線的裝置。");
	if (!usable_uplink_channel(wish->band, target.channel)) return failed("無線回程不能使用頻道 " + std::to_string(target.channel) + "。");
	const auto radios = config.radios();
	const auto radio = std::find_if(radios.begin(), radios.end(), [&](const auto& known) { return known.band == wish->band && known.enabled; });
	if (radio == radios.end()) return failed("無線回程要用的頻段沒有開啟。");
	SectionEditor uplink{plan, section, std::string{kUplinkSection}};
	if (section != nullptr && section->get("device") != radio->name) release_channel(plan, config);
	const auto* device = config.section(radio->name);
	const auto channel = std::to_string(target.channel);
	uplink.set("device", radio->name);
	uplink.set(kChannelNote, channel + " " + earlier_channel(config, *device).value_or(channel_option(*device)), false);
	SectionEditor{plan, device, device->id}.set("channel", channel, false);
	uplink.set("mode", "sta");
	// Never attached to a network: that would put it into the bridge at once.
	uplink.remove("network");
	uplink.set("bssid", target.bssid.str(), false);
	uplink.credentials(wish->backhaul, Security::wpa2);
	uplink.enable();
	// The driver has one station per radio and its scripts take the first section,
	// even a disabled one like that of the switched off repeater mode.
	for (std::size_t i{0}; i < config.sections().size(); ++i) {
		const auto& other = config.sections()[i];
		if (other.id == kUplinkSection) break;
		if (other.type != "wifi-iface" || other.get("mode") != "sta" || other.get("device") != radio->name) continue;
		plan.commands += "reorder wireless." + std::string{kUplinkSection} + "=" + std::to_string(i) + "\n";
		plan.reload = true;
		break;
	}
	finish(plan);
	return plan;
}

Plan plan_restore(const WirelessConfig& config, const std::optional<WirelessConfig>& previous) {
	Plan plan;
	for (const auto& radio : config.radios()) {
		const auto* section = config.main_section(radio.name);
		if (section == nullptr) continue;
		SectionEditor main{plan, section, section->id};
		if (!previous) {
			main.remove("multi_ap", false);
			continue;
		}
		const auto* old = previous->section(section->id);
		if (old == nullptr) continue;
		for (const auto* option : {"ssid", "encryption", "key", "disabled", "multi_ap"}) {
			const bool reload{std::string_view{option} != "multi_ap"};
			if (old->find(option) != nullptr) {
				main.set(option, old->get(option), reload);
			} else {
				main.remove(option, reload);
			}
		}
	}
	release_channel(plan, config);
	for (const auto& section : config.sections()) {
		if (section.type != "wifi-iface" || !section.id.starts_with(kOwnPrefix)) continue;
		plan.commands += "delete wireless." + section.id + "\n";
		plan.reload = true;
	}
	finish(plan);
	return plan;
}

std::string interface_name(Band band, bool uplink, std::size_t index) {
	const auto* prefix = band == Band::ghz5 ? (uplink ? "apclix" : "rax") : (uplink ? "apcli" : "ra");
	return prefix + std::to_string(index);
}

std::optional<std::string> profile_value(std::string_view profile, std::string_view key) {
	while (!profile.empty()) {
		const auto end = std::min(profile.find('\n'), profile.size());
		auto line = profile.substr(0, end);
		profile.remove_prefix(std::min(end + 1, profile.size()));
		if (!line.starts_with(key) || line.size() <= key.size() || line[key.size()] != '=') continue;
		line.remove_prefix(key.size() + 1);
		while (!line.empty() && is_space(line.back())) line.remove_suffix(1);
		while (!line.empty() && is_space(line.front())) line.remove_prefix(1);
		return std::string{line};
	}
	return std::nullopt;
}

}  // namespace mesh::mtwifi

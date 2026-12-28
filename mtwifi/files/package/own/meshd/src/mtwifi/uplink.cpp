#include "uplink.hpp"

#include <algorithm>
#include <array>
#include <set>

#include "requests.hpp"

namespace mesh::mtwifi {
namespace {

using namespace std::chrono_literals;
constexpr std::array<const char*, 2> kInterfaces{"apcli0", "apclix0"};
constexpr auto kQuestionInterval = 2s;
constexpr auto kAnswerValid = 11s;  // five lost answers; a "no" counts at once
constexpr std::chrono::seconds kFourAddressWait{15}, kMaxFourAddressWait{600};
constexpr auto kCountInterval = 1s;
constexpr auto kBroadcastInterval = 5s;
constexpr auto kRetry = 5s;
constexpr auto kConnectInterval = 20s;  // time for a scan to end and for a connection
constexpr auto kLaterInterval = 60s;    // then the search is over and the driver tries by itself
constexpr int kFirstAttempts{3};
constexpr auto kSettled = 3s;
constexpr auto kLost = 3min;
constexpr std::chrono::minutes kSurveyInterval{5}, kMaxSurveyInterval{30};
constexpr std::size_t kMaxCandidates{3};  // per survey: each one may change the channel of our own networks
// Asked earlier, the driver lets the caller wait. Measured: 4 s are enough on
// 2.4 GHz, 5 GHz takes about 7 s.
constexpr auto kScanTime2 = 5s, kScanTime5 = 8s;
constexpr int kStateListening{1}, kStateLearning{2}, kStateForwarding{3};

std::string joined(const std::set<std::string>& items) {
	std::string out;
	for (const auto& item : items) out += (out.empty() ? "" : ", ") + item;
	return out;
}

}  // namespace

std::string guard_rules(const MacAddr& bridge, const std::vector<MacAddr>& uplinks, const std::vector<std::string>& cable_ports) {
	std::set<std::string> macs, ports;
	for (const auto& mac : uplinks) macs.insert(mac.str());
	for (const auto& port : cable_ports) ports.insert("\"" + port + "\"");
	std::string out{guard_removal()};
	out +=
	    "table bridge meshd_uplink {\n"
	    "\tcounter loop { }\n"
	    "\tchain pre {\n"
	    "\t\ttype filter hook prerouting priority -300; policy accept;\n";
	// The access point above may send the first broadcast back to us, that is no loop.
	out += "\t\tiifname { \"apcli0\", \"apclix0\" } ether saddr " + bridge.str() + " drop\n";
	out += "\t\tether saddr " + bridge.str() + " counter name loop drop\n";
	if (!macs.empty() && !ports.empty()) out += "\t\tiifname { " + joined(ports) + " } ether saddr { " + joined(macs) + " } counter name loop drop\n";
	return out + "\t}\n}\n";
}

// The first line keeps the second from failing when there is none.
std::string guard_removal() { return "add table bridge meshd_uplink\ndelete table bridge meshd_uplink\n"; }

std::optional<std::uint64_t> counter_packets(std::string_view nft_json) {
	constexpr std::string_view key{"\"packets\""};
	auto position = nft_json.find(key);
	if (position == std::string_view::npos) return std::nullopt;
	position = nft_json.find_first_not_of(": \t\n", position + key.size());
	std::uint64_t value{0};
	std::size_t digits{0};
	for (; position < nft_json.size() && nft_json[position] >= '0' && nft_json[position] <= '9' && digits < 19; ++position, ++digits) {
		value = value * 10 + static_cast<std::uint64_t>(nft_json[position] - '0');
	}
	return digits == 0 ? std::nullopt : std::optional{value};
}

std::string probe_address(const MacAddr& uplink) {
	return "169.254." + std::to_string(uplink.octets[4] % 254 + 1) + "." + std::to_string(uplink.octets[5] % 254 + 1);
}

Uplink::Uplink(const WifiDriverOptions& options, System& system, Processes& processes, Settings& settings, Offers offers)
    : options_{options}, system_{system}, processes_{processes}, settings_{settings}, offers_{std::move(offers)} {}

void Uplink::config_changed(const std::optional<WirelessConfig>& config) {
	if (!config) return;
	const bool foreign{config->repeater_enabled()};
	if (foreign && want_bridged_) set_bridged(false);  // as long as it is ours
	foreign_ = foreign;
	const auto uplink = foreign_ ? std::nullopt : config->uplink();
	const auto name = uplink ? interface_name(uplink->band, true, 0) : std::string{};
	const auto target = uplink ? uplink->target : UplinkTarget{};
	const bool same_peer{name == interface_ && target.bssid == target_.bssid};
	if (!same_peer) {
		set_bridged(false);
		four_address_until_ = {};
		last_survey_.reset();
		survey_interval_ = {};
		four_address_wait_ = kFourAddressWait;
	}
	if (!same_peer || target.channel != target_.channel) {
		next_connect_ = {};
		attempts_ = 0;
		lost_since_.reset();
		end_trial();
	}
	interface_ = name;
	band_ = uplink ? uplink->band : Band::ghz2;
	target_ = target;
}

bool Uplink::configure(Band band, const BssConfig& backhaul, const UplinkTarget& target) {
	if (!offers_(band, target.channel)) {
		log(LogLevel::error, "這台沒有提供無線回程要用的頻道 " + std::to_string(target.channel) + "。");
		return false;
	}
	return settings_.want_uplink(UplinkWish{band, backhaul, target});
}

void Uplink::disable() {
	set_bridged(false);
	settings_.want_uplink(std::nullopt);
}

void Uplink::reconnect() {
	// Asking while connected would cut the connection first.
	if (!associated() && !trial_) connect();
}

void Uplink::restarted() {
	next_connect_ = {};
	attempts_ = 0;
	associated_since_.reset();
	lost_since_.reset();
	search_ended_ = false;
	end_trial();
}

// The driver's own search (ApCliAutoConnect) goes to the channel of the strongest
// access point of that name, and after some attempts in vain it forgets the BSSID.
// The Wi-Fi scripts start it each time, so it is ended first. Without it the driver
// tries every two seconds, only on the present channel and only that BSSID.
void Uplink::connect() {
	if (interface_.empty() || connecting_ || surveying_ || settings_.busy() || now_ < next_connect_ || !system_.up(interface_)) return;
	if (survey_due()) {
		// In place of an attempt, so that the last one has had its time.
		start_survey();
		return;
	}
	next_connect_ = now_ + (++attempts_ < kFirstAttempts ? kConnectInterval : kLaterInterval);
	send_target();
}

void Uplink::send_target() {
	connecting_ = true;
	const auto channel = "Channel=" + std::to_string(wanted().channel);
	const auto bssid = "ApCliBssid=" + wanted().bssid.str();
	next_step({"ApCliAutoConnect=0", "ApCliEnable=0", channel, bssid, "ApCliEnable=1"}, now_);
}

void Uplink::next_step(std::vector<std::string> steps, Time now) {
	// Both share the radio.
	const auto access_point = interface_name(band_, false, 0);
	const auto radio = system_.up(access_point) ? access_point : interface_;
	const bool channel_step{!steps.empty() && steps.front().starts_with("Channel=")};
	// The driver reports an error when the channel is the same already.
	if (channel_step && (wanted().channel == 0 || system_.channel(radio) == wanted().channel)) steps.erase(steps.begin());
	if (steps.empty() || interface_.empty() || settings_.busy()) {
		connecting_ = false;
		return;
	}
	const auto step = steps.front();
	steps.erase(steps.begin());
	const auto name = step.starts_with("Channel=") ? radio : interface_;
	auto done = [this, step, target = wanted(), rest = std::move(steps)](const ProcessResult& result, Time then) {
		now_ = then;
		if (result.status != 0 || target != wanted()) {
			// Never go on without the BSSID; the whole is repeated later.
			if (result.status != 0) log(LogLevel::warning, "iwpriv " + step + " 失敗，稍後再試。");
			connecting_ = false;
			return;
		}
		next_step(rest, then);
	};
	processes_.run({"iwpriv", name, "set", step}, {}, 10s, now, std::move(done));
}

// Repeated, because the driver ignores the end of its search during a scan.
void Uplink::keep_connected() {
	if (trial_) {
		follow_trial();
		return;
	}
	if (!associated()) {
		associated_since_.reset();
		search_ended_ = false;
		if (interface_.empty())
			lost_since_.reset();
		else if (!lost_since_)
			lost_since_ = now_;
		connect();
		return;
	}
	lost_since_.reset();
	survey_interval_ = {};
	if (!associated_since_) associated_since_ = now_;
	attempts_ = 0;
	if (search_ended_ || connecting_ || surveying_ || settings_.busy() || now_ - *associated_since_ < kSettled) return;
	// Connected by the search itself perhaps: then it would go on after a loss. By
	// now nothing is in progress, so this does not disturb the connection.
	search_ended_ = true;
	processes_.run({"iwpriv", interface_, "set", "ApCliAutoConnect=0"}, {}, 10s, now_);
}

// The unit above may have changed its channel while we did not hear it. Not with a
// cable: then it tells us the new one itself.
bool Uplink::survey_due() const {
	if (!lost_since_ || now_ - *lost_since_ < kLost || associated() || cable_connected()) return false;
	if (last_survey_ && now_ - *last_survey_ < std::max(survey_interval_, kSurveyInterval)) return false;
	return system_.up(interface_name(band_, false, 0));
}

void Uplink::start_survey() {
	survey_interval_ = std::clamp(survey_interval_ * 2, kSurveyInterval, kMaxSurveyInterval);
	last_survey_ = now_;
	surveying_ = true;
	survey_.clear();
	log(LogLevel::info, "無線回程中斷已久，搜尋上層裝置的頻道。");
	processes_.run({"iwpriv", interface_name(band_, false, 0), "set", "SiteSurvey=1"}, {}, 10s, now_, [this](const ProcessResult& result, Time now) {
		now_ = now;
		if (result.status == 0)
			read_survey_at_ = now + (band_ == Band::ghz5 ? kScanTime5 : kScanTime2);
		else
			finish_survey();
	});
}

// One buffer of the driver holds only the strongest twenty or so, the argument is
// the number of the first record.
void Uplink::read_survey(Time now) {
	const auto first = survey_.empty() ? std::size_t{0} : survey_.back().number + 1;
	std::vector<std::string> command{"iwpriv", interface_name(band_, false, 0), "get_site_survey"};
	if (first != 0) command.push_back(std::to_string(first));
	processes_.run(command, {}, 15s, now, [this, first](const ProcessResult& result, Time then) {
		now_ = then;
		const auto entries = result.status == 0 ? parse_site_survey(result.output) : std::vector<SurveyEntry>{};
		const bool more{!entries.empty() && entries.front().number == first && entries.back().number >= first};
		if (more) survey_.insert(survey_.end(), entries.begin(), entries.end());
		if (more && survey_.size() < kMaxSurveyEntries && survey_.back().number + 1 < kMaxSurveyEntries) {
			read_survey(then);
		} else {
			finish_survey();
		}
	});
}

void Uplink::finish_survey() {
	surveying_ = false;
	next_connect_ = {};
	auto entries = std::exchange(survey_, {});
	// Somebody may have connected us or changed the settings during the search.
	if (interface_.empty() || settings_.busy() || associated() || cable_connected()) return;
	const auto config = settings_.read();
	const auto uplink = config ? config->uplink() : std::nullopt;
	if (!uplink) return;
	// The address may belong to another network of that unit now.
	std::erase_if(entries, [name = shown_name(uplink->backhaul.ssid)](const auto& entry) { return !entry.name.empty() && entry.name != name; });
	if (std::any_of(entries.begin(), entries.end(), [&](const auto& entry) { return entry.bssid == target_.bssid; })) {
		const auto channel = channel_of(entries, target_.bssid);
		const auto present = target_.channel != 0 ? target_.channel : system_.channel(interface_name(band_, false, 0)).value_or(0);
		if (!channel || *channel == present) return;
		if (!usable_uplink_channel(band_, *channel)) {
			log(LogLevel::warning, "上層裝置在頻道 " + std::to_string(*channel) + "，無線回程不能使用。");
			return;
		}
		log(LogLevel::info, "上層裝置在頻道 " + std::to_string(*channel) + "，無線回程跟著變更。");
		save_target({target_.bssid, *channel});
		return;
	}
	// The proof needs the Multi-AP mode, the way back needs a known channel.
	if (!map_active_ || target_.channel == 0) return;
	candidates_.clear();
	for (const auto& entry : entries) {
		const UplinkTarget candidate{entry.bssid, entry.channel};
		if (candidates_.size() == kMaxCandidates) break;
		if (!entry.wpa2 || !same_unit(target_.bssid, entry.bssid) || channel_of(entries, entry.bssid) != entry.channel) continue;
		if (!usable_uplink_channel(band_, entry.channel) || !offers_(band_, entry.channel)) continue;
		if (std::find(candidates_.begin(), candidates_.end(), candidate) == candidates_.end()) candidates_.push_back(candidate);
	}
	if (!candidates_.empty()) try_next();
}

bool Uplink::save_target(const UplinkTarget& target) {
	const auto config = settings_.read();
	const auto uplink = config && !config->repeater_enabled() ? config->uplink() : std::nullopt;
	return uplink && uplink->band == band_ && uplink->target == target_ && configure(band_, uplink->backhaul, target);
}

// The unit above gives its backhaul network another address when the number of its
// networks changes, for example with the guest network.
void Uplink::try_next() {
	if (candidates_.empty()) {
		end_trial();
		return;
	}
	trial_ = candidates_.front();
	candidates_.erase(candidates_.begin());
	trial_until_ = now_ + kConnectInterval;
	trial_proved_ = false;
	log(LogLevel::info, "上層裝置的位址可能已改變，試著連線到 " + trial_->bssid.str() + "（頻道 " + std::to_string(trial_->channel) + "）。");
	send_target();
}

void Uplink::follow_trial() {
	if (settings_.busy()) {
		// Our own wish, or a newer one that counts more.
		if (!trial_saved_) end_trial();
		return;
	}
	// With a saved one target_ is up to date by now, also when writing has failed.
	if (trial_saved_ || interface_.empty() || cable_connected()) {
		end_trial();
		return;
	}
	if (trial_proved_ && trial_joined()) {
		log(LogLevel::info, "上層裝置的新位址是 " + trial_->bssid.str() + "。");
		trial_saved_ = save_target(*trial_);
		if (!trial_saved_) end_trial();
		return;
	}
	if (now_ >= trial_until_ && !connecting_) try_next();
}

void Uplink::end_trial() {
	if (trial_) next_connect_ = {};
	trial_.reset();
	candidates_.clear();
	trial_proved_ = trial_saved_ = false;
}

bool Uplink::trial_joined() const {
	return trial_ && !interface_.empty() && !settings_.restarting() && system_.carrier(interface_) && system_.peer(interface_) == trial_->bssid;
}

// The unit above may have set its backhaul role only after we joined. The driver
// decides about 4-address links when joining, so that is repeated.
void Uplink::demand_four_address(bool map_active) {
	if (four_address()) four_address_wait_ = kFourAddressWait;
	if (!map_active || !associated() || four_address()) {
		three_address_since_.reset();
		return;
	}
	if (!three_address_since_) three_address_since_ = now_;
	if (now_ - *three_address_since_ < four_address_wait_ || connecting_ || surveying_ || settings_.busy()) return;
	log(LogLevel::warning, "無線回程不是 4-address 連線，重新連線。");
	three_address_since_.reset();
	four_address_wait_ = std::min(four_address_wait_ * 2, kMaxFourAddressWait);
	next_connect_ = {};
	connect();
}

bool Uplink::associated() const {
	return !interface_.empty() && !settings_.restarting() && system_.carrier(interface_) && system_.peer(interface_) == target_.bssid;
}

// Another unit with the same name could be one below us: never let it stay.
void Uplink::check_peer() {
	if (interface_.empty() || settings_.restarting() || !system_.carrier(interface_)) return;
	const auto peer = system_.peer(interface_);
	if (!peer || *peer == target_.bssid) return;
	four_address_until_ = {};
	if (want_bridged_ || bridged()) set_bridged(false);
	if (trial_) return;
	if (now_ < next_connect_ || connecting_ || settings_.busy()) return;
	log(LogLevel::warning, "無線回程連到 " + peer->str() + " 而不是 " + target_.bssid.str() + "，重新連線。");
	connect();
}

std::vector<std::string> Uplink::cables() const {
	const auto separate = system_.read_file(kSeparatePorts).value_or(std::string{});
	auto ports = options_.cable_ports;
	std::erase_if(ports, [&](const auto& port) { return separate_port(separate, port); });
	return ports;
}

bool Uplink::cable_connected() const {
	const auto ports = cables();
	return std::any_of(ports.begin(), ports.end(),
	                   [&](const auto& port) { return system_.bridge_state(options_.bridge, port).has_value() && system_.carrier(port); });
}

bool Uplink::port_settling() const {
	const auto ports = cables();
	return std::any_of(ports.begin(), ports.end(), [&](const auto& port) {
		const auto state = system_.bridge_state(options_.bridge, port);
		return state && (*state == kStateListening || *state == kStateLearning) && system_.carrier(port);
	});
}

void Uplink::start_probe() {
	if (probe_running_ || probe_wanted_) return;
	probe_result_.reset();
	if (bridged() || !associated()) {
		// Cannot be asked now; "same network" is the answer that does no harm.
		probe_result_ = true;
		return;
	}
	probe_wanted_ = true;
	step();
}

bool Uplink::bridged() const {
	if (foreign_) return false;
	return std::any_of(kInterfaces.begin(), kInterfaces.end(), [&](const auto* name) { return system_.bridge_state(options_.bridge, name).has_value(); });
}

bool Uplink::set_bridged(bool wanted) {
	if (!wanted) {
		want_bridged_ = false;
		take_out();
		step();
		return true;
	}
	if (foreign_ || !associated() || settings_.busy() || probe_running_ || probe_wanted_) return false;
	if (want_bridged_) return true;
	if (now_ < next_guard_) return false;
	want_bridged_ = true;
	step();
	return true;
}

void Uplink::take_out() {
	if (foreign_) return;
	bool changed{false};
	for (const auto* name : kInterfaces) {
		if (system_.bridge_state(options_.bridge, name)) changed = system_.change_bridge(options_.bridge, name, false) || changed;
	}
	announce_ = false;
	if (!changed) return;
	log(LogLevel::info, "無線回程已離開區域網路橋接。");
	if (cable_connected()) announce();
}

void Uplink::join() {
	if (!want_bridged_) return;
	if (associated() && system_.change_bridge(options_.bridge, interface_, true)) {
		counted_ = 0;
		loop_ = false;
		announce_ = true;
		next_count_ = now_ + kCountInterval;
		next_broadcast_ = now_ + 1s;
		log(LogLevel::info, "無線回程 " + interface_ + " 已加入區域網路橋接。");
		return;
	}
	want_bridged_ = false;
	next_guard_ = now_ + kRetry;
}

// The guard is there before the uplink joins, and gone before a probe: it would
// drop the answer.
void Uplink::step() {
	if (guard_ == Guard::installing || guard_ == Guard::removing || probe_running_) return;
	if (want_bridged_ && guard_ == Guard::off) {
		const auto bridge = system_.address(options_.bridge);
		if (!bridge) {
			want_bridged_ = false;
			return;
		}
		std::vector<MacAddr> uplinks;
		for (const auto* name : kInterfaces) {
			if (const auto mac = system_.address(name)) uplinks.push_back(*mac);
		}
		guard_ = Guard::installing;
		processes_.run({"nft", "-f", "-"}, guard_rules(*bridge, uplinks, options_.cable_ports), 10s, now_, [this](const ProcessResult& result, Time now) {
			now_ = now;
			guard_present_ = true;
			guard_ = result.status == 0 ? Guard::on : Guard::off;
			if (guard_ == Guard::on) {
				join();
			} else {
				log(LogLevel::error, "無法建立迴圈防護，無線回程不加入橋接。");
				want_bridged_ = false;
				next_guard_ = now + kRetry;
			}
			step();
		});
		return;
	}
	if (!want_bridged_ && guard_present_ && now_ >= next_guard_) {
		guard_ = Guard::removing;
		processes_.run({"nft", "-f", "-"}, guard_removal(), 10s, now_, [this](const ProcessResult& result, Time now) {
			now_ = now;
			guard_ = Guard::off;
			guard_present_ = result.status != 0;
			if (guard_present_) next_guard_ = now + kRetry;
			step();
		});
		return;
	}
	if (probe_wanted_ && !guard_present_) run_probe();
}

void Uplink::run_probe() {
	probe_wanted_ = false;
	const auto mac = interface_.empty() ? std::nullopt : system_.address(interface_);
	if (!mac) {
		probe_result_ = true;
		return;
	}
	const auto address = probe_address(*mac);
	const auto name = interface_;
	if (!system_.change_address(name, address, true)) {
		log(LogLevel::error, "無法設定檢查用的位址，視為同一個網路。");
		probe_result_ = true;
		return;
	}
	probe_running_ = true;
	processes_.run({"arping", "-D", "-q", "-c", "3", "-w", "3", "-I", options_.bridge, address}, {}, 10s, now_,
	               [this, name, address](const ProcessResult& result, Time now) {
		               now_ = now;
		               system_.change_address(name, address, false);
		               if (result.status < 0 || result.status > 1) log(LogLevel::error, "arping 執行失敗，視為同一個網路。");
		               probe_running_ = false;
		               // Without the uplink nobody could have answered.
		               probe_result_ = result.status != 0 || !associated();
		               step();
	               });
}

void Uplink::announce() {
	const auto address = system_.ipv4(options_.bridge);
	if (!address.empty()) processes_.run({"arping", "-U", "-q", "-c", "2", "-I", options_.bridge, "-s", address, address}, {}, 10s, now_);
}

void Uplink::watch() {
	const auto state = system_.bridge_state(options_.bridge, interface_);
	if (!state) {
		// Somebody else or a restart of Wi-Fi took it out.
		want_bridged_ = false;
		return;
	}
	if (announce_ && *state == kStateForwarding) {
		announce_ = false;
		announce();
	}
	if (now_ >= next_broadcast_) {
		// This must never come back to us.
		next_broadcast_ = now_ + kBroadcastInterval;
		processes_.run({"arping", "-D", "-q", "-c", "1", "-w", "1", "-I", options_.bridge, "169.254.0.1"}, {}, 5s, now_);
	}
	if (now_ >= next_count_ && !counting_) {
		next_count_ = now_ + kCountInterval;
		counting_ = true;
		processes_.run({"nft", "-j", "list", "counter", "bridge", "meshd_uplink", "loop"}, {}, 5s, now_, [this](const ProcessResult& result, Time now) {
			now_ = now;
			counting_ = false;
			if (guard_ != Guard::on || !want_bridged_) return;
			const auto packets = result.status == 0 ? counter_packets(result.output) : std::nullopt;
			if (!packets) {
				// Without the guard a loop would stay unnoticed.
				log(LogLevel::error, "迴圈防護無法讀取，無線回程離開橋接。");
				next_guard_ = now + kRetry;
				want_bridged_ = false;
				take_out();
			} else if (*packets > counted_) {
				counted_ = *packets;
				loop_ = true;
			}
		});
	}
}

void Uplink::poll(Time now, bool map_active) {
	now_ = now;
	map_active_ = map_active;
	if (read_survey_at_ && now >= *read_survey_at_) {
		read_survey_at_.reset();
		read_survey(now);
	}
	check_peer();
	keep_connected();
	demand_four_address(map_active);
	if (want_bridged_ && guard_ == Guard::on) watch();
	step();
	if (map_active && now >= next_question_ && (associated() || trial_joined())) {
		next_question_ = now + kQuestionInterval;
		const auto index = system_.index(interface_);
		if (index != 0) system_.write_oid(interface_, abi::kOidWapp | abi::kOidWrite, query(abi::Query::uplink, index));
	}
}

void Uplink::answer(std::uint32_t ifindex, bool connected, bool four_address) {
	if (interface_.empty() || ifindex != system_.index(interface_)) return;
	four_address_until_ = connected && four_address ? now_ + kAnswerValid : Time{};
	// The interface has a carrier before the keys are exchanged. A link with four
	// addresses exists only after that, so the other side knows our password.
	if (!connected)
		trial_proved_ = false;
	else if (four_address && trial_joined() && !connecting_)
		trial_proved_ = true;
}

void Uplink::state_changed(std::uint32_t ifindex, bool connected) {
	if (!connected) answer(ifindex, false, false);
	check_peer();
}

void Uplink::leave() {
	const bool used{want_bridged_ || guard_ != Guard::off};
	want_bridged_ = false;
	take_out();
	if (used) processes_.run({"nft", "-f", "-"}, guard_removal(), 5s, now_);
}

}  // namespace mesh::mtwifi

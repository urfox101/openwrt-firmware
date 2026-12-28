#include "daemon.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <algorithm>
#include <csignal>
#include <random>
#include <stdexcept>
#include <thread>

#include "config_store.hpp"
#include "device_state.hpp"
#include "mesh/engine.hpp"
#include "mesh/platform.hpp"
#include "platform/agent_uplink.hpp"
#include "platform/backhaul.hpp"
#include "platform/bridge_guard.hpp"
#include "platform/control_protocol.hpp"
#include "platform/control_socket.hpp"
#include "platform/lan_refresh.hpp"
#include "platform/process.hpp"
#include "platform/status.hpp"
#include "platform/supervisor.hpp"
#include "platform/system.hpp"
#include "wiring.hpp"

namespace mesh::app {
namespace {

using namespace mesh::platform;

constexpr const char* kUplinkFile{"/etc/meshd/uplink"};
constexpr const char* kUplinkNetworkFile{"/etc/meshd/uplink-network"};  // on demand only, contains the key
constexpr std::chrono::seconds kFileCheckInterval{1};                   // the repeater mode does not wait for us

wsc::DeviceDescription describe_device(const MacAddr& al_mac) {
	wsc::DeviceDescription device;
	// Stable per device: a fixed prefix and its address.
	device.uuid = {0x6d, 0x65, 0x73, 0x68, 0x64, 0x00, 0x50, 0x00, 0x80, 0x00};
	std::ranges::copy(al_mac.octets, device.uuid.begin() + 10);
	// "Nokia EA0326GMP" or "JDCloud RE-CP-03"
	const auto model = read_line("/tmp/sysinfo/model");
	const auto space = model.find(' ');
	const bool known{space != std::string::npos && space > 0 && space + 1 < model.size()};
	device.manufacturer = known ? model.substr(0, std::min<std::size_t>(space, 64)) : "Nokia";
	device.model_name = model.empty() ? "EA0326GMP" : model.substr(0, 32);
	device.model_number = known ? model.substr(space + 1, 32) : "EA0326GMP";
	device.serial = al_mac.str();
	device.device_name = read_line("/proc/sys/kernel/hostname").substr(0, 32);
	return device;
}

std::unique_ptr<Driver> require_driver() {
	auto driver = make_driver();
	if (!driver) throw std::runtime_error{"no Wi-Fi driver"};
	return driver;
}

class Daemon {
public:
	Daemon(Config config, std::vector<std::string> problems, const MacAddr& al_mac)
	    : config_{std::move(config)},
	      config_problems_{std::move(problems)},
	      controller_role_{config_.acts_as_controller()},
	      store_{config_},
	      loop_{{SIGTERM, SIGINT, SIGHUP}},
	      driver_{require_driver()},
	      transport_{loop_, {kBridge, al_mac}},
	      al_{transport_, al_mac, std::random_device{}()},
	      device_{describe_device(al_mac)},
	      control_{loop_, kControlSocket, [this](std::string_view line, Time now) { return request(line, now); }} {}
	~Daemon() { loop_.remove(driver_->descriptor()); }

	int run();

private:
	void connect_events();
	void tick(Time now);
	void read_wireless(Time now);
	void start_agent(Time now);
	void start_uplink(Time now);
	void save_target(const std::string& text) { save(kUplinkFile, target_on_disk_, text); }
	void save_network(const std::string& text) { save(kUplinkNetworkFile, network_on_disk_, text); }
	static void save(const char* file, std::string& on_disk, const std::string& text);
	void follow_path(Time now);
	void configured(const MacAddr& controller, const std::vector<BssConfig>& networks);
	void load_backhaul();
	void offer_backhaul(const UciPackage& wireless);
	void reload();
	void restore();
	[[nodiscard]] bool uplink_allowed() const { return uplink_ && !suspended_ && uplink_->allowed(); }

	std::string request(std::string_view line, Time now);
	std::string carry_out(const Request& request, Time now);
	std::string status(Time now) const;
	[[nodiscard]] std::map<std::string, WirelessDetails> wireless_details() const;

	Config config_;
	std::vector<std::string> config_problems_;
	bool controller_role_;
	ConfigStore store_;
	EventLoop loop_;
	std::unique_ptr<Driver> driver_;
	BridgeTransport transport_;
	AbstractionLayer al_;
	wsc::DeviceDescription device_;
	std::unique_ptr<Agent> agent_;
	std::unique_ptr<Controller> controller_;
	// Two units must not act in step, see UplinkPolicy.
	UplinkPolicy policy_{std::random_device{}()};
	std::unique_ptr<AgentUplink> uplink_;  // agent
	std::string target_on_disk_, network_on_disk_;
	std::optional<BssConfig> backhaul_;  // controller
	BackhaulOffer offer_{driver_->radio()};
	std::string offer_problem_;
	std::optional<UplinkState> path_;  // standby (by cable) or active (by the uplink)
	std::optional<Process> lan_program_;
	LanRefresh lan_refresh_{{
	    [] { return LanAddress{interface_address(kBridge), default_gateway(read_file("/proc/net/route").value_or(std::string{}), kBridge)}; },
	    [this](const std::vector<std::string>& program) { return (lan_program_ = Process::start(program, {})).has_value(); },
	    [this] { return lan_program_ ? lan_program_->poll() : std::optional<int>{-1}; },
	    [this] { lan_program_.reset(); },
	}};
	bool guard_{false};
	bool suspended_{false};  // after "restore": answers requests, does nothing else

	FileStamp wireless_stamp_;
	Time next_file_check_{};
	bool repeater_{false};
	LocalNetworks local_;
	std::vector<BssConfig> shared_;
	UciPackage wireless_;
	ControlServer control_;
};

int Daemon::run() {
	const auto now = Clock::now();
	target_on_disk_ = read_file(kUplinkFile, 256).value_or(std::string{});
	network_on_disk_ = read_file(kUplinkNetworkFile, 256).value_or(std::string{});
	guard_ = install_bridge_guard();
	if (!guard_) log(LogLevel::error, "無法設定 nftables，橋接會自行轉送 1905 訊息");
	for (const auto& problem : config_problems_) log(LogLevel::warning, problem);
	connect_events();
	if (controller_role_) load_backhaul();
	read_wireless(now);
	transport_.refresh(now);
	(void)transport_.take_new_cable();  // everything is new now
	if (controller_role_) {
		controller_ = std::make_unique<Controller>(al_, Controller::Options{device_, shared_, config_.approved, config_.steering}, wsc::system_random());
		start_agent(now);                                                              // lets the Wi-Fi of this device take part in topology and steering
		if (has_uplink_section(wireless_) && !repeater_) driver_->uplink().disable();  // was an agent before
		save_target({});
		save_network({});
	} else {
		start_agent(now);
		start_uplink(now);
	}
	log(LogLevel::info, std::string{controller_role_ ? "主控" : "成員"} + "已啟動，位址 " + al_.al_mac().str());

	const int result{loop_.run()};
	if (driver_->uplink().bridged() && !repeater_) driver_->uplink().set_bridged(false);
	store_.finish();
	return result;
}

void Daemon::connect_events() {
	if (!loop_.add(driver_->descriptor(), EPOLLIN, [this](std::uint32_t) { driver_->dispatch(Clock::now()); })) throw std::runtime_error{"driver events"};
	driver_->radio().on_event([this](const RadioEvent& event) {
		const auto now = Clock::now();
		if (const auto* applied = std::get_if<ApplyFinished>(&event); applied != nullptr && controller_role_) offer_.finished(applied->ok, now);
		if (agent_) agent_->radio_event(event, now);
	});
	transport_.on_details([this] { return wireless_details(); });
	transport_.on_frame([this](const Frame& frame, Time now) {
		if (!suspended_) al_.receive(frame, now);
	});
	al_.on_message([this](const Received& message, Time now) {
		if (agent_) agent_->receive(message, now);
		if (controller_) controller_->receive(message, now);
	});
	loop_.on_signal([this](int signal) {
		if (signal == SIGHUP) {
			reload();
		} else {
			loop_.stop(0);
		}
	});
	loop_.on_tick([this](Time now) { tick(now); });
}

void Daemon::tick(Time now) {
	driver_->tick(now);
	transport_.tick(now);
	if (now >= next_file_check_) read_wireless(now);
	if (!suspended_) {
		al_.tick(now);
		if (agent_) agent_->tick(now);
		if (controller_) {
			controller_->tick(now);
			offer_.tick(now);
		}
	}
	const bool cable{transport_.take_new_cable()};
	if (uplink_allowed()) {
		const auto agent = agent_->status();
		uplink_->tick(agent.uplinks, agent.controller_reachable, cable, now);
		follow_path(now);
	}
	store_.tick(now);
	control_.tick(now);
}

// The controller hands out what is set on this device, so it follows changes.
void Daemon::read_wireless(Time now) {
	next_file_check_ = now + kFileCheckInterval;
	const auto stamp = file_stamp(kWirelessFile);
	if (stamp == wireless_stamp_) return;
	auto package = read_uci_file(kWirelessFile);
	if (!package) return;  // keep what is known, look again later
	wireless_stamp_ = stamp;
	wireless_ = std::move(*package);
	repeater_ = repeater_active(wireless_);
	if (suspended_) return;
	if (uplink_) uplink_->wireless_changed(wireless_, now);
	if (!controller_role_) return;

	offer_backhaul(wireless_);
	local_ = read_local_networks(wireless_);
	auto networks = networks_to_share(config_, local_, backhaul_);
	if (networks.empty() || networks == shared_) return;
	shared_ = std::move(networks);
	if (controller_) controller_->set_networks(shared_, now);
}

void Daemon::start_agent(Time now) {
	Agent::Options options;
	options.device = device_;
	options.controller = config_.controller;
	options.supports_wpa3 = config_.wpa3;
	options.ports = [this] { return transport_.ports(); };
	options.local_controller = controller_.get();
	agent_ = std::make_unique<Agent>(al_, driver_->radio(), std::move(options), wsc::system_random());
	agent_->on_configured([this](const MacAddr& controller, const std::vector<BssConfig>& networks) { configured(controller, networks); });
	agent_->tick(now);
}

void Daemon::start_uplink(Time now) {
	auto& control = driver_->uplink();
	if (!config_.uplink) {
		if (has_uplink_section(wireless_)) control.disable();
		save_target({});
		save_network({});
		return;
	}
	const auto policy = [this](const UplinkInputs& inputs, Time when) {
		const auto state = policy_.update(inputs, when);
		return UplinkDriver::Decision{state, policy_.wants_probe()};
	};
	if (!config_.uplink_on_demand) save_network({});
	uplink_ =
	    std::make_unique<AgentUplink>(control, policy,
	                                  AgentUplink::Files{[] { return read_uci_file(kWirelessFile); }, [this](const std::string& text) { save_target(text); },
	                                                     [this](const std::string& text) { save_network(text); }},
	                                  config_.uplink_band, wireless_, target_on_disk_, now, AgentUplink::OnDemand{config_.uplink_on_demand, network_on_disk_});
}

void Daemon::save(const char* file, std::string& on_disk, const std::string& text) {
	if (text == on_disk) return;
	const bool done{text.empty() ? ::unlink(file) == 0 || errno == ENOENT : write_private_file(file, text)};
	if (!done) log(LogLevel::error, "無法儲存無線回程的對象");
	on_disk = text;  // one attempt per change: a full flash does not get better by writing
}

void Daemon::follow_path(Time now) {
	const auto state = uplink_->state();
	if (state == UplinkState::active || state == UplinkState::standby) {
		// By cable from the start is nothing new.
		if (path_ != state && (path_ || state == UplinkState::active)) lan_refresh_.request(now);
		path_ = state;
	} else if (path_ == UplinkState::active) {
		// Gone or being checked again. Coming back counts as a change.
		path_ = UplinkState::off;
		lan_refresh_.cancel();
	}
	lan_refresh_.tick(now, state == UplinkState::standby || forwarding(kBridge, "apcli0") || forwarding(kBridge, "apclix0"));
}

void Daemon::configured(const MacAddr& controller, const std::vector<BssConfig>& networks) {
	if (!uplink_ || config_.controller != controller) return;  // only the user binds
	const auto backhaul = std::ranges::find(networks, true, &BssConfig::backhaul);
	uplink_->set_backhaul(backhaul == networks.end() ? std::nullopt : std::optional{*backhaul});
}

// Created once and then kept, also while it is not offered: agents without a
// cable know nothing else to come back with.
void Daemon::load_backhaul() {
	if (!config_.uplink) return;
	const auto text = read_file(kBackhaulFile, 256);
	if (text) backhaul_ = parse_backhaul(*text);
	if (backhaul_) return;
	if (file_stamp(kBackhaulFile) != FileStamp{}) log(LogLevel::warning, "無線回程的網路資料無法使用，重新產生");
	auto created = make_backhaul(al_.al_mac(), wsc::system_random());
	// Another one after the next start would lock out who got this one.
	if (write_private_file(kBackhaulFile, backhaul_text(created)))
		backhaul_ = std::move(created);
	else
		log(LogLevel::error, "無法儲存無線回程的網路資料");
}

void Daemon::offer_backhaul(const UciPackage& wireless) {
	const auto before = std::exchange(offer_problem_, {});
	BackhaulOffer::Wish wish;
	for (const auto& device : radios_with_backhaul(wireless)) wish[device] = {};
	if (config_.uplink && driver_->needs_restart()) return;  // has a problem text of its own
	if (config_.uplink && !backhaul_) {
		offer_problem_ = "無法儲存無線回程的網路資料，沒有提供無線回程。";
	} else if (config_.uplink) {
		auto place = find_backhaul_place(wireless, config_.uplink_band);
		if (place.problem.empty()) wish[place.device] = {*backhaul_};
		offer_problem_ = std::move(place.problem);
	}
	if (!offer_problem_.empty() && offer_problem_ != before) log(LogLevel::warning, offer_problem_);
	offer_.want(std::move(wish));
}

void Daemon::reload() {
	const auto package = read_uci_file(kConfigFile);
	if (!package) {
		log(LogLevel::error, "設定檔有錯，繼續使用原來的設定");
		return;
	}
	const auto next = read_config(*package).config;
	if (next == config_) return;
	// Approvals and steering can change while running, everything else needs a fresh start.
	Config live{config_};
	live.approved = next.approved;
	live.steering = next.steering;
	if (!(live == next) || !controller_ || next.acts_as_controller() != controller_role_) {
		loop_.stop(kRestart);
		return;
	}
	const auto now = Clock::now();
	const auto before = config_.approved;
	config_ = next;
	store_.save(config_, now);
	for (const auto& mac : before) {
		if (std::ranges::find(config_.approved, mac) == config_.approved.end()) controller_->remove(mac);
	}
	for (const auto& mac : config_.approved) {
		if (std::ranges::find(before, mac) == before.end()) controller_->approve(mac, now);
	}
	controller_->set_steering(config_.steering);
}

void Daemon::restore() {
	agent_.reset();
	controller_.reset();
	suspended_ = true;
	if (!repeater_) driver_->uplink().disable();
	uplink_.reset();
	save_target({});
	save_network({});
	lan_refresh_.cancel();
	clean_up_bridge();
	guard_ = false;
	config_.enabled = false;
	config_.controller.reset();
}

std::string Daemon::request(std::string_view line, Time now) {
	const auto parsed = parse_request(line);
	return parsed ? carry_out(*parsed, now) : error_reply("看不懂的要求");
}

std::string Daemon::carry_out(const Request& request, Time now) {
	using Command = Request::Command;
	if (request.command == Command::status) return status(now);
	if (suspended_) return error_reply("Mesh 已停用");
	switch (request.command) {
		case Command::approve: {
			if (!controller_) return error_reply("這台不是主控");
			auto& approved = config_.approved;
			if (request.mac == al_.al_mac()) return error_reply("這是本機");
			if (std::ranges::find(approved, request.mac) != approved.end()) return ok_reply();
			if (approved.size() >= kMaxApproved) return error_reply("已達核准數量上限");
			approved.push_back(request.mac);
			controller_->approve(request.mac, now);
			break;
		}
		case Command::remove:
			if (!controller_) return error_reply("這台不是主控");
			std::erase(config_.approved, request.mac);
			controller_->remove(request.mac);
			break;
		case Command::steering: {
			if (!controller_) return error_reply("這台不是主控");
			const auto settings = request.steering.applied_to(config_.steering);
			if (!steering_in_range(settings)) return error_reply("數值超出範圍");
			config_.steering = settings;
			controller_->set_steering(settings);
			break;
		}
		case Command::join:
			if (controller_role_) return error_reply("這台不是成員");
			if (request.mac == al_.al_mac()) return error_reply("這是本機");
			if (uplink_ && config_.controller != request.mac) uplink_->forget();
			config_.controller = request.mac;
			agent_->confirm(request.mac);
			break;
		case Command::forget_controller:
			if (controller_role_) return error_reply("這台不是成員");
			config_.controller.reset();
			start_agent(now);
			if (uplink_) uplink_->forget();
			break;
		case Command::restore: {
			restore();
			const bool restored{driver_->restore_previous()};
			store_.save(config_, now);
			return restored ? ok_reply() : error_reply("Mesh 已停用，但沒有可還原的 Wi-Fi 設定");
		}
		case Command::status:
			break;
	}
	store_.save(config_, now);
	return ok_reply();
}

std::string Daemon::status(Time now) const {
	StatusInput input;
	input.version = kVersion;
	input.config = config_;
	input.controller = controller_role_;
	input.al_mac = al_.al_mac();
	input.driver = read_driver_state();
	input.repeater = repeater_;
	input.ports = transport_.ports();
	input.networks = shared_;
	input.problems = config_problems_;
	input.problems.insert(input.problems.end(), local_.problems.begin(), local_.problems.end());
	if (controller_role_ && shared_.empty()) input.problems.emplace_back("這台沒有可以分享的 Wi-Fi");
	if (!offer_problem_.empty()) input.problems.push_back(offer_problem_);
	if (!guard_) input.problems.emplace_back("無法設定 nftables，橋接會自行轉送 1905 訊息");
	if (store_.failed()) input.problems.emplace_back("無法儲存 meshd 的設定");
	if (config_.uplink && driver_->needs_restart()) input.problems.emplace_back("無線回程需要先準備 Wi-Fi 驅動程式並重新開機");
	input.self = describe_self(al_.al_mac(), device_.device_name, driver_->radio());
	if (agent_) input.agent = agent_->status();
	if (controller_) {
		input.nodes = controller_->nodes(now);
		input.steering_log = controller_->steering_log(now);
	}
	if (uplink_allowed()) {
		const auto& uplink = driver_->uplink();
		input.uplink = uplink_->state();
		input.uplink_target = uplink_->target();
		input.uplink_associated = uplink.associated();
		input.uplink_four_address = uplink.four_address();
		input.uplink_bridged = uplink.bridged();
	}
	return status_json(input);
}

std::map<std::string, WirelessDetails> Daemon::wireless_details() const {
	std::map<std::string, WirelessDetails> result;
	const auto radios = driver_->radio().radios();
	const auto describe = [](const RadioInfo& radio) {
		WirelessDetails details;
		details.band = radio.band;
		details.channel = radio.channel;
		details.ht = !radio.ht_caps.empty();
		details.vht = !radio.vht_caps.empty();
		details.he = !radio.he_caps.empty();
		return details;
	};
	for (const auto& bss : driver_->radio().networks()) {
		const auto radio = std::ranges::find(radios, bss.ruid, &RadioInfo::ruid);
		if (radio == radios.end()) continue;
		auto details = describe(*radio);
		details.bssid = bss.bssid;
		result.emplace(bss.interface, details);
	}
	// The uplink shares the radio, and so the channel, of the networks on its band.
	for (const auto& [interface, band] : {std::pair{"apcli0", Band::ghz2}, std::pair{"apclix0", Band::ghz5}}) {
		const auto radio = std::ranges::find(radios, band, &RadioInfo::band);
		if (radio == radios.end() || !in_bridge(kBridge, interface)) continue;
		auto details = describe(*radio);
		details.station = true;
		details.bssid = associated_bssid(interface).value_or(MacAddr{});
		result.insert_or_assign(interface, details);
	}
	return result;
}

}  // namespace

int run_daemon() {
	const UniqueFd lock{::open(kLockFile, O_RDWR | O_CREAT | O_CLOEXEC, 0600)};
	// `meshd ctl` holds it for a moment to see whether somebody is here.
	bool locked{false};
	for (int i{0}; lock && !locked && i < 10; ++i) {
		locked = ::flock(lock.get(), LOCK_EX | LOCK_NB) == 0;
		if (!locked) std::this_thread::sleep_for(std::chrono::milliseconds{100});
	}
	if (!locked) {
		log(LogLevel::error, "meshd 已在執行");
		return 1;
	}
	const auto package = read_uci_file(kConfigFile);
	if (!package) {
		log(LogLevel::error, "無法讀取 /etc/config/meshd");
		return 1;
	}
	auto [config, problems] = read_config(*package);
	if (!config.enabled) return 0;
	MacAddr bridge;
	for (int i{0}; i < 60 && (bridge = interface_mac(kBridge)).is_zero(); ++i) std::this_thread::sleep_for(std::chrono::seconds{1});
	if (bridge.is_zero()) {
		log(LogLevel::error, "找不到 br-lan");
		return 1;
	}
	const MacAddr al_mac{config.al_mac.value_or(derive_al_mac(bridge))};
	return Daemon{std::move(config), std::move(problems), al_mac}.run();
}

}  // namespace mesh::app

#include "driver.hpp"

#include <algorithm>
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "driver_abi.hpp"
#include "events.hpp"
#include "radio.hpp"
#include "uplink.hpp"

namespace mesh::mtwifi {
namespace {

using namespace std::chrono_literals;
constexpr auto kQuestionInterval = 3s;
constexpr auto kRefreshInterval = 10s;
constexpr auto kRefreshDelay = 500ms;  // interfaces come and go in groups
constexpr int kMessagesPerCall{64};    // so that a flood cannot stop the main loop

class Driver final : public WifiDriver {
public:
	Driver(WifiDriverOptions options, std::unique_ptr<System> system)
	    : options_{std::move(options)},
	      system_{std::move(system)},
	      processes_{*system_},
	      settings_{
	          options_, *system_, processes_, {[this] { uplink_.set_bridged(false); }, [this] { return interfaces(); }, [this](Time now) { restarted(now); }}},
	      radio_{*system_, processes_, settings_},
	      uplink_{options_, *system_, processes_, settings_, [this](Band band, std::uint8_t channel) { return radio_.offers(band, channel); }} {
		refresh();
		uplink_.set_bridged(false);  // perhaps left there by a crash
		if (needs_restart()) log(LogLevel::warning, "Wi-Fi 驅動程式不是以 Mesh 模式啟動，請執行 meshd-prepare enable 並重新開機。");
	}
	~Driver() override {
		radio_.clear_blocks();
		uplink_.leave();
		quiet_backhaul(std::nullopt);
	}

	RadioControl& radio() override { return radio_; }
	UplinkControl& uplink() override { return uplink_; }
	int descriptor() const override { return system_->descriptor(); }
	bool needs_restart() const override { return !map_active_; }
	bool busy() const override { return settings_.busy(); }
	bool restore_previous() override { return settings_.want_restore(); }

	void dispatch(Time now) override {
		radio_.poll(now);
		for (int i{0}; i < kMessagesPerCall; ++i) {
			const auto message = system_->receive();
			if (!message) break;
			if (message->empty()) {
				handle(Overrun{}, now);
				continue;
			}
			for (const auto& event : parse_netlink(*message)) {
				std::visit([&](const auto& value) { handle(value, now); }, event);
			}
		}
		processes_.poll(now);
	}

	void tick(Time now) override {
		was_busy_ = was_busy_ || settings_.busy();
		dispatch(now);
		// A scan must not meet a restart of Wi-Fi, and it only takes seconds.
		if (!uplink_.surveying()) settings_.poll(now);
		const bool busy{settings_.busy()};
		if (was_busy_ && !busy) next_refresh_ = now;
		was_busy_ = busy;
		// Until the new settings are in force everything is in between.
		if (!busy && now >= next_refresh_) {
			next_refresh_ = now + kRefreshInterval;
			if (refresh()) radio_.emit(NetworksChanged{});
		}
		// After refresh(), so that networks() already tells the new ones.
		if (!busy) {
			if (const auto ok = settings_.take_outcome()) radio_.emit(ApplyFinished{*ok});
		}
		if (!settings_.restarting() && now >= next_questions_) {
			next_questions_ = now + kQuestionInterval;
			radio_.questions(now);
		}
		uplink_.poll(now, map_active_);
	}

private:
	bool refresh() {
		map_active_ = read_map_mode();
		auto text = system_->read_file(options_.wireless_config);
		const auto config = text ? WirelessConfig::parse(*text) : std::nullopt;
		const auto hash = std::hash<std::string>{}(text.value_or(std::string{}));
		const bool edited{hash != config_hash_};
		config_hash_ = hash;
		uplink_.config_changed(config);
		std::set<Band> bands;
		if (const auto uplink = config ? config->uplink() : std::nullopt) bands.insert(uplink->band);
		radio_.set_uplink_bands(std::move(bands));
		if (config) quiet_backhaul(config);
		return radio_.refresh(config, map_active_) || edited;
	}

	// netifd lets the bridge send broadcasts back to the Wi-Fi port they came from.
	// The driver takes a 4-address unit behind that port for moved to our side then,
	// forgets who is behind it, and drops all unicast there until it hears from them
	// again. Between units on that network the driver forwards by itself. netifd sets
	// it again with every start of the interface, so this is repeated.
	void quiet_backhaul(const std::optional<WirelessConfig>& config) {
		std::set<std::string> backhaul;
		for (const auto& point : config ? config->access_points() : std::vector<WirelessConfig::AccessPoint>{}) {
			if (point.section.starts_with("meshd_") && point.config.backhaul && !point.config.fronthaul) backhaul.insert(point.interface);
		}
		std::erase_if(quiet_ports_, [&](const auto& port) {
			if (backhaul.contains(port)) return false;
			if (system_->hairpin(options_.bridge, port) == false) system_->set_hairpin(options_.bridge, port, true);
			return true;
		});
		for (const auto& port : backhaul) {
			if (system_->hairpin(options_.bridge, port) != true) continue;
			if (system_->set_hairpin(options_.bridge, port, false)) {
				quiet_ports_.insert(port);
			} else {
				log(LogLevel::warning, "無法關閉 " + port + " 的橋接回送，無線回程可能遺失封包。");
			}
		}
	}

	void restarted(Time now) {
		radio_.restarted();
		next_refresh_ = now + kRefreshInterval;
		next_questions_ = now;
		uplink_.restarted();
		refresh();
		radio_.emit(NetworksChanged{});
	}

	bool read_map_mode() const {
		const auto wanted = [](const std::optional<std::string>& value) { return value && value->size() == 1 && value->front() == abi::kMapModeWanted; };
		const auto profile_ok = [&](const auto& path) {
			const auto text = system_->read_file(path);
			return text && wanted(profile_value(*text, "MapMode"));
		};
		auto boot = system_->read_file(options_.boot_map_mode);
		while (boot && !boot->empty() && (boot->back() == '\n' || boot->back() == '\r')) boot->pop_back();
		return wanted(boot) && !options_.profiles.empty() && std::all_of(options_.profiles.begin(), options_.profiles.end(), profile_ok);
	}

	std::optional<std::vector<std::uint32_t>> interfaces() const {
		const auto config = settings_.read();
		if (!config) return std::nullopt;
		std::vector<std::uint32_t> out;
		for (const auto& point : config->access_points()) {
			if (!system_->up(point.interface)) return std::nullopt;
			out.push_back(system_->index(point.interface));
		}
		return out;
	}

	void refresh_soon(Time now) { next_refresh_ = std::min(next_refresh_, now + kRefreshDelay); }

	void handle(const LinkEvent& event, Time now) {
		if (event.name.starts_with("ra") || event.name.starts_with("apcli")) refresh_soon(now);
	}
	void handle(const StationReport& report, Time) {
		if (report.kind == StationReport::Kind::uplink) {
			uplink_.answer(report.ifindex, report.connected, report.info.is_backhaul);
		} else {
			radio_.handle(report);
		}
	}
	void handle(const ChannelReport&, Time now) { refresh_soon(now); }
	void handle(const UplinkReport& report, Time) { uplink_.state_changed(report.ifindex, report.connected); }
	void handle(const Overrun&, Time now) {
		radio_.events_lost();
		next_refresh_ = next_questions_ = now;
	}
	template <typename Event>
	void handle(const Event& event, Time) {
		radio_.handle(event);
	}

	const WifiDriverOptions options_;
	const std::unique_ptr<System> system_;
	Processes processes_;
	Settings settings_;
	Radio radio_;
	Uplink uplink_;

	bool map_active_{false};
	bool was_busy_{false};
	std::set<std::string> quiet_ports_;  // where we have changed the bridge
	std::size_t config_hash_{0};
	Time next_refresh_{}, next_questions_{};
};

}  // namespace

std::unique_ptr<WifiDriver> make_driver(WifiDriverOptions options, std::unique_ptr<System> system) {
	return std::make_unique<Driver>(std::move(options), std::move(system));
}

}  // namespace mesh::mtwifi

namespace mesh {

std::vector<std::string> find_wifi_profiles(const std::string& directory) {
	const auto pair = [&](const std::string& chip) { return std::vector{directory + "/" + chip + ".dbdc.b0.dat", directory + "/" + chip + ".dbdc.b1.dat"}; };
	auto mt7986 = pair("mt7986-ax6000");
	std::error_code error;
	return std::filesystem::exists(mt7986.front(), error) ? mt7986 : pair("mt7981");
}

}  // namespace mesh

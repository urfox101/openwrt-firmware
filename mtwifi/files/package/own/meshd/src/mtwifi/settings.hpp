#pragma once
// Brings /etc/config/wireless to the wanted state and restarts Wi-Fi once.

#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "mesh/mtwifi.hpp"
#include "processes.hpp"
#include "wireless_config.hpp"

namespace mesh::mtwifi {

class Settings {
public:
	enum class Stage : std::uint8_t { idle, writing, restarting, settling };

	struct Hooks {
		std::function<void()> before_restart;  // the uplink has to leave the bridge
		// Indexes of all access points there should be, nullopt while one is missing.
		std::function<std::optional<std::vector<std::uint32_t>>()> interfaces;
		std::function<void(Time)> restarted;
	};

	Settings(const WifiDriverOptions& options, System& system, Processes& processes, Hooks hooks)
	    : options_{options}, system_{system}, processes_{processes}, hooks_{std::move(hooks)} {}

	// All of them only note what is wanted; the work starts with the next poll(),
	// so that several wishes share one restart. False when it is not possible.
	bool want_networks(const std::map<std::string, std::vector<BssConfig>>& networks);
	bool want_uplink(const std::optional<UplinkWish>& wish);
	bool want_restore();

	void poll(Time now);
	[[nodiscard]] bool busy() const { return stage_ != Stage::idle || wanted() || interrupted_; }
	[[nodiscard]] bool restarting() const { return stage_ == Stage::restarting || stage_ == Stage::settling; }
	[[nodiscard]] std::optional<WirelessConfig> read() const;
	// Whether the last accepted want_networks() is in force; told once.
	[[nodiscard]] std::optional<bool> take_outcome() { return std::exchange(outcome_, std::nullopt); }

private:
	[[nodiscard]] bool wanted() const { return !networks_.empty() || uplink_ || restore_; }
	[[nodiscard]] Plan plan(const WirelessConfig& config) const;
	[[nodiscard]] std::string marker() const { return options_.uci_changes + "/restart-needed"; }
	void begin(Time now);
	void written(const ProcessResult& result, Time now);
	void restart(Time now);
	void watch_interfaces(Time now);
	void complete(bool ok);
	void give_up(const std::string& reason, Time now);

	const WifiDriverOptions& options_;
	System& system_;
	Processes& processes_;
	Hooks hooks_;

	Stage stage_{Stage::idle};
	std::map<std::string, std::vector<BssConfig>> networks_, writing_networks_;
	std::optional<std::optional<UplinkWish>> uplink_, writing_uplink_;
	bool restore_{false}, writing_restore_{false};
	bool restart_after_{false};
	bool interrupted_{false}, started_{false};
	bool owed_{false};      // a restart for settings from before
	bool reloaded_{true};   // the last "wifi reload" was accepted
	bool copied_{false};    // the copy of the previous settings is from this time
	std::string original_;  // the file as it was before we wrote
	bool apply_waiting_{false}, apply_running_{false};
	std::optional<bool> outcome_;
	int attempts_{0};
	Time restarted_at_{}, unchanged_since_{};
	std::optional<std::vector<std::uint32_t>> interfaces_;
	bool replaced_{false};
};

}  // namespace mesh::mtwifi

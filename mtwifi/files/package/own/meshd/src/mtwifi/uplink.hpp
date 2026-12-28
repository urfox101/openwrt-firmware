#pragma once

#include <utility>

#include "mesh/mtwifi.hpp"
#include "processes.hpp"
#include "settings.hpp"
#include "site_survey.hpp"

namespace mesh::mtwifi {

// Text for "nft -f -". Counts frames of our own that come back over another way,
// which only happens when there is a loop.
[[nodiscard]] std::string guard_rules(const MacAddr& bridge, const std::vector<MacAddr>& uplinks, const std::vector<std::string>& cable_ports);
[[nodiscard]] std::string guard_removal();
[[nodiscard]] std::optional<std::uint64_t> counter_packets(std::string_view nft_json);
// Link-local address derived from the uplink's MAC address.
[[nodiscard]] std::string probe_address(const MacAddr& uplink);

class Uplink final : public UplinkControl {
public:
	using Offers = std::function<bool(Band, std::uint8_t)>;  // whether the radio has that channel

	Uplink(const WifiDriverOptions& options, System& system, Processes& processes, Settings& settings, Offers offers);

	bool configure(Band band, const BssConfig& backhaul, const UplinkTarget& target) override;
	void disable() override;
	void reconnect() override;
	[[nodiscard]] bool associated() const override;
	[[nodiscard]] bool four_address() const override { return associated() && now_ < four_address_until_; }
	[[nodiscard]] bool cable_connected() const override;
	[[nodiscard]] bool port_settling() const override;
	[[nodiscard]] bool loop_detected() override { return std::exchange(loop_, false); }
	void start_probe() override;
	[[nodiscard]] std::optional<bool> probe_result() override { return std::exchange(probe_result_, std::nullopt); }
	bool set_bridged(bool bridged) override;
	[[nodiscard]] bool bridged() const override;

	void config_changed(const std::optional<WirelessConfig>& config);
	void poll(Time now, bool map_active);
	void answer(std::uint32_t ifindex, bool connected, bool four_address);  // of the driver to our question
	void state_changed(std::uint32_t ifindex, bool connected);
	void restarted();  // Wi-Fi: its scripts have started the driver's own search
	void leave();      // the bridge, for good
	[[nodiscard]] bool surveying() const { return surveying_; }

private:
	enum class Guard : std::uint8_t { off, installing, on, removing };

	[[nodiscard]] std::vector<std::string> cables() const;  // the cable ports of the home network
	void join();
	void take_out();
	void step();
	void run_probe();
	void watch();
	void announce();
	void check_peer();
	void connect();
	void next_step(std::vector<std::string> steps, Time now);
	void keep_connected();
	void demand_four_address(bool map_active);
	[[nodiscard]] bool survey_due() const;
	void start_survey();
	void read_survey(Time now);
	void finish_survey();
	bool save_target(const UplinkTarget& target);
	void send_target();
	void try_next();
	void follow_trial();
	void end_trial();
	[[nodiscard]] const UplinkTarget& wanted() const { return trial_ ? *trial_ : target_; }
	[[nodiscard]] bool trial_joined() const;

	const WifiDriverOptions& options_;
	System& system_;
	Processes& processes_;
	Settings& settings_;
	Offers offers_;

	Time now_{};
	std::string interface_;  // empty when not configured
	Band band_{Band::ghz2};
	UplinkTarget target_;  // the only access point we accept
	bool foreign_{false};  // the repeater mode owns the uplink
	Time four_address_until_{}, next_question_{}, next_connect_{};
	bool connecting_{false};
	int attempts_{0};
	std::optional<Time> associated_since_;
	bool search_ended_{false};
	std::optional<Time> three_address_since_;
	std::chrono::seconds four_address_wait_{15};  // doubles as long as it is in vain

	std::optional<Time> lost_since_, last_survey_;
	std::chrono::minutes survey_interval_{0};  // doubles until connected
	bool surveying_{false};
	std::optional<Time> read_survey_at_;
	std::vector<SurveyEntry> survey_;

	// Access points that could be the one above with a new address, one at a time.
	std::vector<UplinkTarget> candidates_;
	std::optional<UplinkTarget> trial_;
	Time trial_until_{};
	bool trial_proved_{false}, trial_saved_{false};
	bool map_active_{false};

	bool want_bridged_{false}, announce_{false}, loop_{false};
	Guard guard_{Guard::off};
	bool guard_present_{true};  // perhaps from a daemon that crashed
	Time next_guard_{}, next_count_{}, next_broadcast_{};
	bool counting_{false};
	std::uint64_t counted_{0};

	bool probe_wanted_{false}, probe_running_{false};
	std::optional<bool> probe_result_;
};

}  // namespace mesh::mtwifi

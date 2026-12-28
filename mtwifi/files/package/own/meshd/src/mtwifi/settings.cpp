#include "settings.hpp"

#include <utility>

namespace mesh::mtwifi {
namespace {

using namespace std::chrono_literals;
constexpr int kAttempts{3};
// netifd starts the work after "wifi reload" has returned, so the interfaces of
// before are still there for a while. A small change can leave them as they are.
constexpr auto kSettled = 3s;
constexpr auto kNothingReplaced = 15s;
constexpr auto kSettleLimit = 120s;  // both radios one after the other, with a new start of the driver

void append(Plan& plan, Plan more) {
	plan.commands += more.commands;
	plan.reload = plan.reload || more.reload;
	plan.changes_main = plan.changes_main || more.changes_main;
	if (plan.error.empty()) plan.error = std::move(more.error);
}

}  // namespace

std::optional<WirelessConfig> Settings::read() const {
	const auto text = system_.read_file(options_.wireless_config);
	return text ? WirelessConfig::parse(*text) : std::nullopt;
}

bool Settings::want_networks(const std::map<std::string, std::vector<BssConfig>>& networks) {
	const auto config = read();
	if (!config) return false;
	const auto plan = plan_networks(*config, networks);
	if (!plan.error.empty()) {
		log(LogLevel::error, plan.error);
		return false;
	}
	outcome_.reset();
	if (plan.commands.empty() && !busy() && reloaded_) {
		outcome_ = true;
		return true;
	}
	for (const auto& [radio, wanted] : networks) networks_[radio] = wanted;
	apply_waiting_ = true;
	restore_ = false;
	return true;
}

bool Settings::want_uplink(const std::optional<UplinkWish>& wish) {
	const auto config = read();
	if (!config) return false;
	const auto plan = plan_uplink(*config, wish);
	if (!plan.error.empty()) {
		log(LogLevel::error, plan.error);
		return false;
	}
	if (plan.commands.empty() && !busy()) return true;
	uplink_ = wish;
	return true;
}

bool Settings::want_restore() {
	const auto config = read();
	if (!config || (!system_.read_file(options_.previous_config) && plan_restore(*config, std::nullopt).commands.empty())) return false;
	if (std::exchange(apply_waiting_, false)) outcome_ = false;
	apply_running_ = false;
	networks_.clear();
	uplink_.reset();
	restore_ = true;
	return true;
}

Plan Settings::plan(const WirelessConfig& config) const {
	Plan plan;
	if (writing_restore_) {
		const auto text = system_.read_file(options_.previous_config);
		const auto previous = text ? WirelessConfig::parse(*text) : std::nullopt;
		if (text && !previous) {
			plan.error = "先前的 Wi-Fi 設定備份無法讀取。";
			return plan;
		}
		append(plan, plan_restore(config, previous));
	}
	if (!writing_networks_.empty()) append(plan, plan_networks(config, writing_networks_));
	if (writing_uplink_) append(plan, plan_uplink(config, *writing_uplink_));
	return plan;
}

void Settings::poll(Time now) {
	if (!started_) {
		started_ = true;
		// Settings were written but the daemon ended before Wi-Fi used them.
		interrupted_ = system_.read_file(marker()).has_value();
	}
	if (stage_ == Stage::idle && (wanted() || interrupted_)) begin(now);
	if (!restarting()) return;
	watch_interfaces(now);
	if (stage_ != Stage::settling) return;
	const bool late{now - restarted_at_ >= kSettleLimit};
	const bool settled{interfaces_ && now - unchanged_since_ >= kSettled && (replaced_ || now - restarted_at_ >= kNothingReplaced)};
	if (!late && !settled) return;
	if (!settled) log(LogLevel::warning, "Wi-Fi 重新啟動後，有介面沒有出現。");
	// Kept after a failure, so that the settings do not wait for ever.
	if (reloaded_) system_.remove_file(marker());
	stage_ = Stage::idle;
	hooks_.restarted(now);
	complete(settled && reloaded_);
}

void Settings::watch_interfaces(Time now) {
	auto present = hooks_.interfaces();
	if (!present || present != interfaces_) {
		replaced_ = true;
		unchanged_since_ = now;
	}
	interfaces_ = std::move(present);
}

void Settings::begin(Time now) {
	writing_networks_ = std::exchange(networks_, {});
	writing_uplink_ = std::exchange(uplink_, std::nullopt);
	writing_restore_ = std::exchange(restore_, false);
	apply_running_ = std::exchange(apply_waiting_, false);
	owed_ = std::exchange(interrupted_, false) || !std::exchange(reloaded_, true);
	restart_after_ = owed_;
	original_ = system_.read_file(options_.wireless_config).value_or(std::string{});
	attempts_ = 0;
	copied_ = false;
	stage_ = Stage::writing;
	written({0, {}}, now);
}

// Also the first step: whatever still differs is written, then checked again,
// because "uci batch" goes on after a line that failed.
void Settings::written(const ProcessResult& result, Time now) {
	const auto config = read();
	if (!config) return give_up("無法讀取 Wi-Fi 設定檔，設定沒有變更。", now);
	const auto todo = plan(*config);
	if (!todo.error.empty()) return give_up(todo.error, now);
	if (todo.commands.empty()) {
		if (writing_restore_) system_.remove_file(options_.previous_config);
		return restart_after_ ? restart(now) : complete(true);
	}
	if (attempts_ == kAttempts) return give_up("Wi-Fi 設定寫入失敗（uci 結束代碼 " + std::to_string(result.status) + "）。", now);
	++attempts_;
	if (todo.changes_main && !writing_restore_ && !system_.read_file(options_.previous_config)) {
		const auto text = system_.read_file(options_.wireless_config);
		if (!text || !system_.write_file(options_.previous_config, *text)) return give_up("無法備份目前的 Wi-Fi 設定，設定沒有變更。", now);
		copied_ = true;
	}
	if (todo.reload) {
		restart_after_ = true;
		if (!system_.write_file(marker(), "1\n")) return give_up("無法寫入 " + marker() + "，設定沒有變更。", now);
	}
	// uci needs the directory, and must not find changes from an interruption there.
	if (!system_.write_file(options_.uci_changes + "/wireless", {})) return give_up("無法寫入 " + options_.uci_changes + "，設定沒有變更。", now);
	processes_.run({"uci", "-q", "-t", options_.uci_changes, "batch"}, todo.commands, 30s, now,
	               [this](const ProcessResult& done, Time then) { written(done, then); });
}

void Settings::restart(Time now) {
	stage_ = Stage::restarting;
	hooks_.before_restart();
	interfaces_ = hooks_.interfaces();
	replaced_ = false;
	unchanged_since_ = now;
	log(LogLevel::info, "Wi-Fi 設定已變更，重新啟動 Wi-Fi。");
	processes_.run({"wifi", "reload"}, {}, 90s, now, [this](const ProcessResult& result, Time then) {
		reloaded_ = result.status == 0;
		if (!reloaded_) log(LogLevel::error, "wifi reload 失敗，結束代碼 " + std::to_string(result.status) + "。");
		restarted_at_ = then;
		stage_ = Stage::settling;
	});
}

void Settings::complete(bool ok) {
	stage_ = Stage::idle;
	writing_networks_.clear();
	writing_uplink_.reset();
	writing_restore_ = false;
	original_.clear();
	// Of an apply() that was replaced by a newer one nobody wants to know.
	if (std::exchange(apply_running_, false) && !apply_waiting_) outcome_ = ok;
}

void Settings::give_up(const std::string& reason, Time now) {
	log(LogLevel::error, reason);
	if (attempts_ > 0 && !original_.empty()) {
		// "uci batch" commits what it could do, and the next restart would use it.
		system_.write_file(options_.uci_changes + "/wireless", {});
		const auto text = system_.read_file(options_.wireless_config);
		if (text != original_ && !system_.write_file(options_.wireless_config, original_)) log(LogLevel::error, "無法還原 Wi-Fi 設定檔。");
	}
	// The next change needs a newer copy.
	if (copied_) system_.remove_file(options_.previous_config);
	complete(false);
	if (owed_) return restart(now);
	system_.remove_file(marker());
}

}  // namespace mesh::mtwifi

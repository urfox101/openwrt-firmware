#include "steering.hpp"

#include <algorithm>

namespace mesh {
namespace {

using std::chrono::minutes;
using std::chrono::seconds;

constexpr seconds kFresh{30};
constexpr seconds kBeaconInterval{60};
constexpr minutes kUnsupportedInterval{60};
constexpr seconds kCapabilityInterval{30};
constexpr seconds kMoveTimeout{10};
constexpr minutes kLongestQuiet{80};
// From 2.4 to 5 GHz of the same device: strong here, and still good there. The way
// back starts at weak_dbm, so there is room between the two.
constexpr int kStrongDbm{-60};
constexpr int kGood5GhzDbm{-67};
// Devices without 5 GHz never answer, so ask them seldom.
constexpr int kBandQuestions{3};
constexpr minutes kBandQuestionInterval{15};
constexpr std::size_t kMaxStations{1024};
constexpr std::size_t kMaxBeacons{16};
constexpr std::size_t kMaxRecords{50};
constexpr MacAddr kAnyBssid{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

bool is_2ghz(std::uint8_t channel) { return channel >= 1 && channel <= 14; }

}  // namespace

Steering::Station* Steering::find_or_add(const MacAddr& station, Time now) {
	const auto found = stations_.find(station);
	if (found != stations_.end()) return &found->second;
	if (stations_.size() >= kMaxStations) return nullptr;
	auto& added = stations_[station];
	added.last_seen = now;
	return &added;
}

void Steering::signal(const MacAddr& mac, const MacAddr& bssid, int dbm, Time measured) {
	const auto found = stations_.find(mac);
	if (found == stations_.end() || found->second.bssid != bssid) return;
	auto& station = found->second;
	if (station.signal && measured < station.signal->when) return;
	// After a gap nobody knows whether it was weak all the time.
	if (station.signal && measured - station.signal->when > kFresh) station.weak_since.reset(), station.strong_since.reset();
	station.signal = Reading{dbm, measured};
	if (dbm >= settings_.weak_dbm) {
		station.weak_since.reset();
	} else if (!station.weak_since) {
		station.weak_since = measured;
	}
	if (dbm < kStrongDbm) {
		station.strong_since.reset();
	} else if (!station.strong_since) {
		station.strong_since = measured;
	}
}

void Steering::beacon(const MacAddr& mac, const MacAddr& bssid, int dbm, Time now) {
	const auto found = stations_.find(mac);
	// Unasked reports have no use.
	if (found == stations_.end() || !found->second.asked_beacon) return;
	auto& beacons = found->second.beacons;
	std::erase_if(beacons, [now](const auto& entry) { return now - entry.second.when >= kFresh; });
	if (beacons.contains(bssid) || beacons.size() < kMaxBeacons) beacons.insert_or_assign(bssid, Reading{dbm, now});
}

void Steering::beacon_unsupported(const MacAddr& mac, Time now) {
	const auto found = stations_.find(mac);
	if (found != stations_.end() && found->second.asked_beacon) found->second.no_beacon_until = now + kUnsupportedInterval;
}

void Steering::capability(const MacAddr& mac, bool supports_btm, Time /*now*/) {
	if (const auto found = stations_.find(mac); found != stations_.end()) found->second.supports_btm = supports_btm;
}

void Steering::btm_status(const MacAddr& mac, std::uint8_t status, Time /*now*/) {
	const auto found = stations_.find(mac);
	if (found == stations_.end() || !found->second.attempt || status == 0) return;
	finish(mac, found->second, false, "裝置拒絕移動（代碼 " + std::to_string(status) + "）");
}

void Steering::unavailable(const MacAddr& mac, Time /*now*/) {
	const auto found = stations_.find(mac);
	if (found != stations_.end() && found->second.attempt) finish(mac, found->second, false, "裝置已不在原本的基地台");
}

void Steering::begin_quiet_time(Station& station, Time now) const {
	auto quiet = settings_.quiet_time;
	const auto longest = std::max<seconds>(kLongestQuiet, quiet);
	for (int i = 0; i < station.failures && quiet < longest; ++i) quiet *= 2;
	station.quiet_until = now + std::min(quiet, longest);
}

std::uint64_t Steering::record(const Client& client, const Target& target, std::string result, Time now) {
	mesh::log(LogLevel::info, "引導 " + client.station.str() + "：" + client.bssid.str() + " -> " + target.bssid.str() + "，" + result);
	if (records_.size() >= kMaxRecords) records_.pop_front();
	records_.push_back(Record{next_record_, now, {0, client.station, client.bssid, target.bssid, std::move(result)}});
	return next_record_++;
}

void Steering::finish(const MacAddr& mac, Station& station, bool success, const std::string& result) {
	mesh::log(LogLevel::info, "引導 " + mac.str() + "：" + result);
	const auto entry = std::ranges::find(records_, station.attempt->record, &Record::id);
	if (entry != records_.end()) entry->content.result = result;
	const auto started = station.attempt->deadline - kMoveTimeout;
	station.attempt.reset();
	station.failures = success ? 0 : std::min(station.failures + 1, 16);
	begin_quiet_time(station, started);
}

void Steering::follow_attempt(const MacAddr& mac, Station& station, Time now) {
	if (!station.attempt) return;
	if (station.bssid == station.attempt->target) {
		finish(mac, station, true, "成功");
	} else if (now >= station.attempt->deadline) {
		finish(mac, station, false, "10 秒內沒有移到目標");
	}
}

std::vector<Steering::Action> Steering::tick(const std::vector<Client>& clients, const std::vector<Target>& targets, Time now) {
	std::vector<Action> actions;
	for (const auto& client : clients) {
		auto* station = find_or_add(client.station, now);
		if (station == nullptr) continue;
		station->last_seen = now;
		if (station->bssid != client.bssid) {
			station->bssid = client.bssid;
			station->signal.reset();
			station->weak_since.reset();
			station->strong_since.reset();
			station->band_questions = 0;
			station->beacons.clear();
			station->no_beacon_until.reset();  // what it offers can differ from one access point to the next
		}
		follow_attempt(client.station, *station, now);
		if (settings_.enabled && !client.is_backhaul)
			if (auto action = consider(client, *station, targets, now)) actions.push_back(std::move(*action));
	}
	// Those that are gone: an attempt still has to end, and the quiet time still counts.
	std::erase_if(stations_, [&](auto& entry) {
		auto& [mac, station] = entry;
		if (station.last_seen == now) return false;
		follow_attempt(mac, station, now);
		return !station.attempt && (!station.quiet_until || now >= *station.quiet_until) && now - station.last_seen >= kBeaconInterval;
	});
	return actions;
}

std::optional<Steering::Action> Steering::consider(const Client& client, Station& station, const std::vector<Target>& targets, Time now) {
	if (station.attempt || (station.quiet_until && now < *station.quiet_until)) return std::nullopt;
	if (!station.signal || now - station.signal->when >= kFresh) return std::nullopt;
	if (settings_.bands && station.strong_since) return consider_5ghz(client, station, targets, now);
	if (!station.weak_since) return std::nullopt;
	if (station.signal->when - *station.weak_since < settings_.weak_for) return std::nullopt;

	const auto here = std::ranges::find(targets, client.bssid, &Target::bssid);
	std::vector<const Target*> possible;
	for (const auto& target : targets) {
		const bool other_band{settings_.bands && here != targets.end() && here->channel != 0 && is_2ghz(target.channel) != is_2ghz(here->channel)};
		if ((target.node != client.node || other_band) && target.ssid == client.ssid && target.channel != 0) possible.push_back(&target);
	}
	if (possible.empty()) return std::nullopt;

	if (!station.supports_btm) {
		if (station.asked_capability && now - *station.asked_capability < kCapabilityInterval) return std::nullopt;
		station.asked_capability = now;
		return AskCapability{client.station, client.node, client.bssid};
	}
	if (!*station.supports_btm) return std::nullopt;

	const Target* best{nullptr};
	int best_dbm{station.signal->dbm + settings_.better_by_db - 1};
	for (const auto* target : possible) {
		const auto report = station.beacons.find(target->bssid);
		if (report == station.beacons.end() || now - report->second.when >= kFresh || report->second.dbm <= best_dbm) continue;
		best = target;
		best_dbm = report->second.dbm;
	}
	if (best == nullptr) return ask_beacon(client, station, possible, now);
	return move(client, station, *best, best_dbm, now);
}

std::optional<Steering::Action> Steering::consider_5ghz(const Client& client, Station& station, const std::vector<Target>& targets, Time now) {
	const auto here = std::ranges::find(targets, client.bssid, &Target::bssid);
	if (here == targets.end() || !is_2ghz(here->channel) || station.signal->when - *station.strong_since < settings_.weak_for) return std::nullopt;
	std::vector<const Target*> possible;
	for (const auto& target : targets)
		if (target.node == client.node && target.ssid == client.ssid && target.channel != 0 && !is_2ghz(target.channel)) possible.push_back(&target);
	if (possible.empty()) return std::nullopt;
	if (!station.supports_btm) {
		if (station.asked_capability && now - *station.asked_capability < kCapabilityInterval) return std::nullopt;
		station.asked_capability = now;
		return AskCapability{client.station, client.node, client.bssid};
	}
	if (!*station.supports_btm) return std::nullopt;
	for (const auto* target : possible) {
		const auto report = station.beacons.find(target->bssid);
		if (report == station.beacons.end() || now - report->second.when >= kFresh) continue;
		station.band_questions = 0;
		if (report->second.dbm >= kGood5GhzDbm) return move(client, station, *target, report->second.dbm, now);
	}
	if (station.band_questions >= kBandQuestions && station.asked_beacon && now - *station.asked_beacon < kBandQuestionInterval) return std::nullopt;
	auto question = ask_beacon(client, station, possible, now);
	if (question) station.band_questions = std::min(station.band_questions + 1, kBandQuestions);
	return question;
}

std::optional<Steering::Action> Steering::move(const Client& client, Station& station, const Target& target, int dbm, Time now) {
	const auto change = std::to_string(station.signal->dbm) + " dBm，目標 " + std::to_string(dbm) + " dBm";
	if (settings_.dry_run) {
		record(client, target, "只記錄，未移動（目前 " + change + "）", now);
		begin_quiet_time(station, now);
		return std::nullopt;
	}
	station.attempt = Attempt{target.bssid, now + kMoveTimeout, record(client, target, "進行中（目前 " + change + "）", now)};
	begin_quiet_time(station, now);
	return Move{client.station, client.node, client.bssid, target};
}

std::optional<Steering::Action> Steering::ask_beacon(const Client& client, Station& station, const std::vector<const Target*>& targets, Time now) {
	if (station.no_beacon_until && now < *station.no_beacon_until) return std::nullopt;
	if (station.asked_beacon && now - *station.asked_beacon < kBeaconInterval) return std::nullopt;
	// One question covers one channel, so take turns. 5 GHz first.
	std::map<std::uint8_t, std::vector<const Target*>, std::greater<>> channels;
	for (const auto* target : targets) channels[target->channel].push_back(target);
	const auto turn = std::next(channels.begin(), static_cast<std::ptrdiff_t>(station.next_channel++ % channels.size()));
	station.asked_beacon = now;
	return AskBeacon{client.station, client.node, turn->second.size() == 1 ? turn->second.front()->bssid : kAnyBssid, client.ssid, turn->first};
}

std::vector<SteeringRecord> Steering::log(Time now) const {
	std::vector<SteeringRecord> result;
	result.reserve(records_.size());
	for (auto entry = records_.rbegin(); entry != records_.rend(); ++entry) {
		result.push_back(entry->content);
		result.back().seconds_ago = std::chrono::duration_cast<seconds>(now - entry->when).count();
	}
	return result;
}

}  // namespace mesh

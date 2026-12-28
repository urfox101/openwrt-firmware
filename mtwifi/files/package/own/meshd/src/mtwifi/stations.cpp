#include "stations.hpp"

#include <algorithm>
#include <utility>

namespace mesh::mtwifi {
namespace {

using namespace std::chrono_literals;
constexpr auto kReportGap = 300ms;   // after the end of a frame
constexpr auto kReportTimeout = 3s;  // when that end never comes
constexpr std::uint8_t kMeasurementReport{39};

}  // namespace

void StationTable::begin(Time now) {
	round_ = now;
	running_ = true;
	news_.clear();
	for (auto& [key, entry] : stations_) entry.seen = false;
}

StationTable::Entry* StationTable::store(const StationInfo& info, Time now, bool& fresh) {
	const Key key{info.mac, info.bssid};
	auto found = stations_.find(key);
	fresh = found == stations_.end();
	if (fresh) {
		if (stations_.size() >= kMaxStations) return nullptr;
		found = stations_.emplace(key, Entry{}).first;
		found->second.joined = now;
	}
	auto& entry = found->second;
	const auto before = entry.info;
	auto high = before.connected_seconds & ~0xFFFFU;
	const auto low = before.connected_seconds & 0xFFFFU;
	entry.info = info;
	// The driver counts bytes in 32 bits and seconds in 16. A smaller number of
	// seconds that is not such an overflow means a new association.
	bool fast_reconnect{false};
	if (info.connected_seconds < low) {
		if (low >= 0xFE00U && info.connected_seconds < 0x200U) {
			high += 0x10000U;
		} else {
			high = 0;
			entry.last_tx = entry.last_rx = 0;
			entry.joined = now;
		}
	} else if (!fresh && high == 0U && info.connected_seconds <= 3U && (info.tx_bytes < entry.last_tx || info.rx_bytes < entry.last_rx)) {
		fast_reconnect = true;
		high = 0;
		entry.last_tx = entry.last_rx = 0;
		entry.joined = now;
	}
	const bool restarted{fast_reconnect || high + info.connected_seconds < before.connected_seconds};
	const auto grow = [&](std::uint64_t total, std::uint64_t value, std::uint32_t& last) {
		const auto delta = static_cast<std::uint32_t>(static_cast<std::uint32_t>(value) - last);
		last = static_cast<std::uint32_t>(value);
		return (restarted ? 0 : total) + delta;
	};
	entry.info.tx_bytes = grow(before.tx_bytes, info.tx_bytes, entry.last_tx);
	entry.info.rx_bytes = grow(before.rx_bytes, info.rx_bytes, entry.last_rx);
	entry.info.connected_seconds = high + info.connected_seconds;
	entry.seen = true;
	return &entry;
}

void StationTable::update(const StationInfo& info, Time now) {
	if (!running_) return;
	bool fresh{false};
	if (store(info, now, fresh) != nullptr && fresh) news_.emplace_back(StationJoined{info.mac, info.bssid});
}

std::vector<RadioEvent> StationTable::end() {
	if (!running_) return {};
	running_ = false;
	for (auto it = stations_.begin(); it != stations_.end();) {
		if (it->second.seen || it->second.joined >= round_) {
			++it;
			continue;
		}
		news_.emplace_back(StationLeft{it->first.first, it->first.second, 0});
		it = stations_.erase(it);
	}
	return std::exchange(news_, {});
}

void StationTable::joined(const StationInfo& info, Time now) {
	bool fresh{false};
	if (auto* entry = store(info, now, fresh)) entry->joined = now;
}

bool StationTable::left(const MacAddr& station, const MacAddr& bssid) { return stations_.erase({station, bssid}) != 0; }

std::vector<StationInfo> StationTable::list() const {
	std::vector<StationInfo> out;
	out.reserve(stations_.size());
	for (const auto& [key, entry] : stations_) out.push_back(entry.info);
	return out;
}

bool StationTable::contains(const MacAddr& station, const MacAddr& bssid) const { return stations_.contains({station, bssid}); }

const MacAddr* StationTable::bssid_of(const MacAddr& station) const {
	const MacAddr* found{nullptr};
	Time newest{};
	for (const auto& [key, entry] : stations_) {
		if (key.first != station || (found != nullptr && entry.joined <= newest)) continue;
		found = &key.second;
		newest = entry.joined;
	}
	return found;
}

bool BlockList::add(const MacAddr& station, const MacAddr& bssid, Time until) {
	for (auto& entry : entries_) {
		if (entry.station != station || entry.bssid != bssid) continue;
		entry.until = until;
		return true;
	}
	if (entries_.size() >= kMaxEntries) return false;
	entries_.push_back({station, bssid, until});
	return true;
}

bool BlockList::remove(const MacAddr& station, const MacAddr& bssid) {
	return std::erase_if(entries_, [&](const Entry& entry) { return entry.station == station && entry.bssid == bssid; }) != 0;
}

std::vector<BlockList::Entry> BlockList::take_expired(Time now) {
	const auto middle = std::stable_partition(entries_.begin(), entries_.end(), [&](const Entry& entry) { return entry.until > now; });
	std::vector<Entry> out(middle, entries_.end());
	entries_.erase(middle, entries_.end());
	return out;
}

void BeaconCollector::add(const BeaconFragment& fragment, Time now) {
	auto found = entries_.find(fragment.station);
	if (found == entries_.end()) {
		if (entries_.size() >= kMaxStations) return;
		found = entries_.emplace(fragment.station, Entry{}).first;
	}
	auto& entry = found->second;
	entry.due = now + kReportTimeout;
	auto& partial = entry.partial;
	if (partial.size() + fragment.data.size() <= kMaxElementSize) {
		partial.insert(partial.end(), fragment.data.begin(), fragment.data.end());
	} else {
		partial.clear();
	}
	if (!fragment.last) return;
	const bool complete{partial.size() >= 5 && partial[0] == kMeasurementReport && partial.size() == partial[1] + 2U};
	if (complete && entry.elements.size() < kMaxElements) entry.elements.push_back(std::move(partial));
	partial.clear();
}

void BeaconCollector::end(const MacAddr& station, Time now) {
	const auto found = entries_.find(station);
	if (found != entries_.end()) {
		found->second.partial.clear();
		found->second.due = now + kReportGap;
	} else if (entries_.size() < kMaxStations) {
		entries_[station].due = now + kReportGap;  // an answer without any network in it
	}
}

std::vector<BeaconReports> BeaconCollector::take_finished(Time now) {
	std::vector<BeaconReports> out;
	for (auto it = entries_.begin(); it != entries_.end();) {
		if (it->second.due > now) {
			++it;
			continue;
		}
		out.push_back({it->first, std::move(it->second.elements)});
		it = entries_.erase(it);
	}
	return out;
}

}  // namespace mesh::mtwifi

#pragma once
// Bookkeeping about the stations: the list with 64-bit counters, networks that
// are closed for some of them, and beacon reports that arrive in pieces.

#include <functional>
#include <map>
#include <vector>

#include "events.hpp"
#include "mesh/radio.hpp"

namespace mesh::mtwifi {

class StationTable {
public:
	static constexpr std::size_t kMaxStations{256};

	// One round of answers: begin, any number of update, end. Whoever was not
	// mentioned has left; end() reports the changes that no event told us about.
	void begin(Time now);
	void update(const StationInfo& info, Time now);  // ignored outside a round
	std::vector<RadioEvent> end();
	void cancel() { running_ = false; }  // some answers were lost

	void joined(const StationInfo& info, Time now);
	bool left(const MacAddr& station, const MacAddr& bssid);

	[[nodiscard]] std::vector<StationInfo> list() const;
	[[nodiscard]] bool contains(const MacAddr& station, const MacAddr& bssid) const;
	[[nodiscard]] const MacAddr* bssid_of(const MacAddr& station) const;  // the newest one

private:
	struct Entry {
		StationInfo info;
		std::uint32_t last_tx{0}, last_rx{0};
		Time joined;
		bool seen{false};
	};
	using Key = std::pair<MacAddr, MacAddr>;  // station, network

	Entry* store(const StationInfo& info, Time now, bool& fresh);  // null when full

	std::map<Key, Entry> stations_;
	std::vector<RadioEvent> news_;
	Time round_{};
	bool running_{false};
};

class BlockList {
public:
	static constexpr std::size_t kMaxEntries{128};
	struct Entry {
		MacAddr station, bssid;
		Time until;
	};

	bool add(const MacAddr& station, const MacAddr& bssid, Time until);  // false when full
	bool remove(const MacAddr& station, const MacAddr& bssid);
	[[nodiscard]] std::vector<Entry> take_expired(Time now);
	[[nodiscard]] const std::vector<Entry>& entries() const { return entries_; }

private:
	std::vector<Entry> entries_;
};

class BeaconCollector {
public:
	static constexpr std::size_t kMaxStations{32};
	static constexpr std::size_t kMaxElements{64};
	static constexpr std::size_t kMaxElementSize{257};

	void add(const BeaconFragment& fragment, Time now);
	void end(const MacAddr& station, Time now);
	// Answers whose last piece is some time ago: a station may use several frames.
	[[nodiscard]] std::vector<BeaconReports> take_finished(Time now);

private:
	struct Entry {
		std::vector<Bytes> elements;
		Bytes partial;
		Time due;
	};
	std::map<MacAddr, Entry> entries_;
};

}  // namespace mesh::mtwifi

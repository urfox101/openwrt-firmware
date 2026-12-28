#include "flows.hpp"

#include <algorithm>

namespace appguard {

void Flows::make_room(std::int64_t now) {
	if (flows_.size() < max_flows)
		return;
	std::erase_if(flows_, [now](const auto &f) { return now - f.second.seen > max_age; });
	if (flows_.size() < max_flows)
		return;
	const auto oldest = std::min_element(flows_.begin(), flows_.end(), [](const auto &a, const auto &b) { return a.second.seen < b.second.seen; });
	flows_.erase(oldest);
}

Target Flows::add(const Segment &segment, std::int64_t now) {
	auto it = flows_.find(segment.flow);
	if (segment.syn) {
		// The first byte has the number after the SYN. Knowing it, segments may come in any order.
		if (it == flows_.end()) {
			make_room(now);
			it = flows_.try_emplace(segment.flow).first;
		}
		it->second = {segment.seq + 1, now, {}, {}};
		return {Status::need_more, {}};
	}
	if (segment.payload.empty())
		return {Status::need_more, {}};
	if (it == flows_.end())
		// The start was not seen, or the target is known already. A repeated first segment still tells.
		return read_target(segment.payload);

	Flow &f = it->second;
	f.seen = now;
	f.early.push_back({segment.seq, {segment.payload.begin(), segment.payload.end()}});
	std::size_t waiting = 0;
	for (bool moved = true; moved;) {
		moved = false;
		waiting = 0;
		for (auto p = f.early.begin(); p != f.early.end();) {
			// Numbers wrap around, so only their distance counts.
			const auto gap = static_cast<std::int32_t>(p->seq - (f.first + static_cast<std::uint32_t>(f.data.size())));
			if (gap > 0) {
				waiting += p->data.size();
				++p;
				continue;
			}
			const auto known = static_cast<std::size_t>(-static_cast<std::int64_t>(gap));
			if (known < p->data.size()) {
				f.data.insert(f.data.end(), p->data.begin() + static_cast<std::ptrdiff_t>(known), p->data.end());
				moved = true;
			}
			p = f.early.erase(p);
		}
	}
	Target t = read_target(f.data);
	if (t.status == Status::need_more && f.data.size() + waiting > max_bytes)
		t.status = Status::unknown;
	if (t.status != Status::need_more)
		flows_.erase(it);
	return t;
}

} // namespace appguard

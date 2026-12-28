#include "watcher.hpp"

#include <algorithm>

namespace wandetect {
namespace {

using namespace std::chrono_literals;

constexpr Seconds kStart{30s};   // for DHCP or PPPoE after a boot
constexpr Seconds kDown{10s};    // the same after the WAN went down
constexpr Seconds kLink{3s};     // a plug that is being pushed in
constexpr Seconds kSettle{40s};  // at most for the spanning tree
constexpr Seconds kBetweenTests{10s};
constexpr Seconds kLasting{60s};  // a WAN that works this long is no accident
constexpr Seconds kIdle{300s};    // an "ifup wan" that gets no answer causes no event
constexpr Seconds kAfterMove{30s};
constexpr Seconds kLongestHold{600s};
constexpr std::array<Seconds, 5> kBackOff{10s, 30s, 60s, 120s, 300s};

// How long the present WAN jack is given. Providers' boxes need minutes to
// start, a second router in the house may be faster after a power cut.
constexpr Seconds kEmpty{10s};
constexpr Seconds kEmptyAfterBoot{120s};
constexpr Seconds kNeverWorked{60s};
constexpr Seconds kReplugged{180s};
constexpr Seconds kPppoeElsewhere{30s};

bool brings_up(const PortResult& result, std::string_view proto) {
	// A PPPoE account is of no use with DHCP only. The reverse is wanted: the web
	// page then asks for the account.
	return result.pppoe || (result.dhcp && result.gateway != 0 && proto != "pppoe");
}

}  // namespace

std::string_view state_text(State state) {
	switch (state) {
		case State::Idle:
			return "idle";
		case State::Searching:
			return "searching";
		case State::Ok:
			return "ok";
		case State::NoSignal:
			return "no_signal";
	}
	return "idle";
}

const Jack* Situation::jack(std::string_view name) const {
	const auto found = std::find_if(jacks.begin(), jacks.end(), [&](const Jack& jack) { return jack.name == name; });
	return found == jacks.end() ? nullptr : &*found;
}

Verdict judge(const Situation& situation, const std::vector<PortResult>& results, const Memory& memory) {
	const auto same_link = [&](const std::string& name) {
		const Jack* const jack{situation.jack(name)};
		const auto noted = memory.links.find(name);
		return jack != nullptr && noted != memory.links.end() && noted->second == jack->changes;
	};
	const auto blocked = [](std::string reason) { return Verdict{std::nullopt, Seconds{0}, std::move(reason)}; };

	for (const auto& result : results) {
		if (result.name == situation.wan && brings_up(result, situation.proto)) return blocked("wan_answers");
	}

	std::vector<const PortResult*> candidates;
	std::string reason{"no_answer"};
	for (const auto& result : results) {
		if (result.name == situation.wan || !result.answers()) continue;
		if (result.on_lan) {
			reason = "lan_conflict";
		} else if (!result.clear() || !brings_up(result, situation.proto)) {
			reason = "unclear";
		} else if (same_link(result.name)) {
			reason = "lan_port";
		} else {
			candidates.push_back(&result);
		}
	}
	if (std::any_of(candidates.begin(), candidates.end(), [](const auto* result) { return result->pppoe; }))
		std::erase_if(candidates, [](const auto* result) { return !result->pppoe; });
	if (candidates.empty()) return blocked(std::move(reason));
	if (candidates.size() > 1) return blocked("several");

	const PortResult& found{*candidates.front()};
	const Jack* const present{situation.jack(situation.wan)};
	const bool linked{present != nullptr && present->carrier};
	const bool worked{memory.worked == situation.wan};
	const bool this_boot{memory.links.contains(situation.wan)};
	if (!linked) return {found.name, worked && !this_boot ? kEmptyAfterBoot : kEmpty, {}};
	if (!worked) return {found.name, kNeverWorked, {}};
	if (same_link(situation.wan)) return blocked("wan_linked");
	if (found.pppoe) return {found.name, kPppoeElsewhere, {}};
	if (this_boot) return {found.name, kReplugged, {}};
	return blocked("wan_linked");
}

std::optional<Seconds> Watcher::step(Seconds now) {
	const Situation situation{outside_.look()};
	if (!situation.enabled) {
		status_.service = Service::None;
		show(State::Idle, now, "switched_off");
		return std::nullopt;
	}
	note_links(situation, now);
	status_.wan = situation.wan;
	const auto idle = [&](std::string reason) -> std::optional<Seconds> {
		down_since_.reset();
		settling_since_.reset();
		status_.service = Service::None;
		show(State::Idle, now, std::move(reason));
		return kIdle;
	};
	if (situation.wan.empty()) return idle("not_a_jack");
	if (situation.proto != "dhcp" && situation.proto != "pppoe") return idle("protocol");
	if (!situation.known) return idle("unknown");
	if (!situation.autostart) return idle("stopped");

	const Jack* const present{situation.jack(situation.wan)};
	if (situation.up && present != nullptr && present->carrier) return working(situation, now);

	if (!down_since_) {
		down_since_ = now;
		settling_since_.reset();
		failures_ = 0;
		next_test_ = std::max({next_test_, now + kDown, started_ + kStart});
		status_.service = Service::None;
		show(State::Searching, now);
	}
	if (std::none_of(situation.jacks.begin(), situation.jacks.end(), [](const Jack& jack) { return jack.carrier; })) {
		status_.service = Service::None;
		show(State::NoSignal, now, "no_link");
		return std::nullopt;
	}
	if (now < next_test_) return next_test_ - now;
	const bool settling{std::any_of(situation.jacks.begin(), situation.jacks.end(), [](const Jack& jack) { return jack.carrier && jack.settling; })};
	if (settling) {
		if (!settling_since_) settling_since_ = now;
		if (now - *settling_since_ < kSettle) return 2s;
	}
	settling_since_.reset();
	return test(situation, now);
}

void Watcher::show(State state, Seconds now, std::string reason) {
	if (status_.state != state) status_.since = now;
	status_.state = state;
	status_.reason = std::move(reason);
}

void Watcher::note_links(const Situation& situation, Seconds now) {
	if (situation.jacks == jacks_) return;
	const auto before = [&](const Jack& jack) {
		const auto found = std::find_if(jacks_.begin(), jacks_.end(), [&](const Jack& other) { return other.name == jack.name; });
		return found != jacks_.end() && found->changes == jack.changes && found->carrier == jack.carrier;
	};
	bool changed{false};
	for (const auto& jack : situation.jacks) {
		if (before(jack)) continue;
		changed = true;
		if (jack.name == situation.wan) wan_changed_ = now;
	}
	// Not for the first look: that is no plug, and the start has its own delay.
	if (changed && !jacks_.empty()) {
		settling_since_.reset();
		failures_ = 0;
		next_test_ = std::max({now + kLink, last_test_ ? *last_test_ + kBetweenTests : now, down_since_ ? *down_since_ + kDown : now, started_ + kStart,
		                       status_.last_change ? *status_.last_change + kAfterMove : now});
	}
	jacks_ = situation.jacks;
}

std::optional<Seconds> Watcher::working(const Situation& situation, Seconds now) {
	down_since_.reset();
	settling_since_.reset();
	status_.service = situation.proto == "pppoe" ? Service::Pppoe : Service::Dhcp;
	show(State::Ok, now);

	Memory memory{situation.wan, {}};
	for (const auto& jack : situation.jacks) {
		if (jack.carrier) memory.links.emplace(jack.name, jack.changes);
	}
	if (memory.worked != memory_.worked) saved_ = false;
	if (memory != memory_) {
		memory_ = std::move(memory);
		outside_.remember(memory_, false);
	}
	const Seconds age{now - status_.since};
	if (age < kLasting) return kLasting - age;
	moves_ = 0;
	if (!saved_) outside_.remember(memory_, true);
	saved_ = true;
	return std::nullopt;
}

Seconds Watcher::back_off(Seconds now) {
	const Seconds wait{kBackOff[std::min(failures_, kBackOff.size() - 1)]};
	++failures_;
	next_test_ = now + wait;
	return wait;
}

std::optional<Seconds> Watcher::test(const Situation& situation, Seconds now) {
	const std::vector<PortResult> results{outside_.probe()};
	now = outside_.now(now);
	last_test_ = now;

	// The test took seconds; somebody may have moved a cable or the WAN may be up.
	const Situation after{outside_.look()};
	const bool same_cables{std::equal(after.jacks.begin(), after.jacks.end(), situation.jacks.begin(), situation.jacks.end(),
	                                  [](const Jack& a, const Jack& b) { return a.name == b.name && a.carrier == b.carrier && a.changes == b.changes; })};
	if (!after.enabled || !after.known || after.up || after.wan != situation.wan || after.proto != situation.proto || !same_cables) {
		next_test_ = now + kBetweenTests;
		return 1s;
	}

	const Choice seen{choose(results, situation.wan)};
	status_.service = seen.service;
	Verdict verdict{judge(situation, results, memory_)};
	if (!verdict.move_to) {
		show(seen.port ? State::Searching : State::NoSignal, now, std::move(verdict.reason));
		return back_off(now);
	}
	show(State::Searching, now, "waiting");
	const Seconds ready{std::max(std::max({started_, down_since_.value_or(now), wan_changed_}) + verdict.patience, hold_until_)};
	if (now < ready) {
		next_test_ = std::max(ready, now + kBetweenTests);
		return next_test_ - now;
	}

	const std::string target{*verdict.move_to};
	const std::size_t backoff_moves{moves_};
	++moves_;
	if (!outside_.assign(target)) {
		now = outside_.now(now);
		hold_until_ = now + std::min(kLongestHold, kAfterMove * (1U << std::min<std::size_t>(backoff_moves, 5)));
		show(State::Searching, now, "failed");
		return back_off(now);
	}
	now = outside_.now(now);
	hold_until_ = now + std::min(kLongestHold, kAfterMove * (1U << std::min<std::size_t>(backoff_moves, 5)));
	status_.wan = target;
	status_.last_change = now;
	show(State::Searching, now, "moved");
	// The new jack gets the time a WAN needs to come up.
	down_since_ = now;
	wan_changed_ = now;
	failures_ = 0;
	next_test_ = now + kAfterMove;
	return kAfterMove;
}

}  // namespace wandetect

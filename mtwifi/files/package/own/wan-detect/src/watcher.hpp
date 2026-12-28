#pragma once
// Decides when to test the jacks and when to move the WAN. No system calls: time
// and everything outside come through the arguments and Outside.
//
// A wrong move is worse than none. The old WAN jack joins the LAN, so a provider
// that is still connected there would meet our DHCP server and our devices, and a
// second router in the house would become "the internet". Hence:
//  - a WAN that works is never touched;
//  - a jack that was connected while the WAN worked is a LAN jack until its cable
//    is pulled out;
//  - a WAN jack that has worked and still holds the same cable keeps its role,
//    however long the provider is down;
//  - the longer the present WAN jack could still be right, the longer it gets.

#include <chrono>
#include <map>

#include "survey.hpp"

namespace wandetect {

using Seconds = std::chrono::seconds;

struct Jack {
	std::string name;
	bool carrier{false};
	std::uint64_t changes{0};  // counted by the kernel, so no replugging is missed
	bool settling{false};      // the switch does not pass frames yet (spanning tree)

	bool operator==(const Jack&) const = default;
};

struct Situation {
	bool enabled{false};  // router mode with automatic WAN
	bool known{false};    // netifd has answered
	std::string wan;      // the jack, empty when the WAN is something else
	std::string proto;
	bool up{false};
	bool autostart{true};  // false after "ifdown wan"
	std::vector<Jack> jacks;

	[[nodiscard]] const Jack* jack(std::string_view name) const;
};

// Survives a restart of the program (links) and of the router (worked).
struct Memory {
	std::string worked;                          // the jack that last had a working WAN
	std::map<std::string, std::uint64_t> links;  // jacks connected at that time, with Jack::changes; empty after a boot

	bool operator==(const Memory&) const = default;
};

enum class State { Idle, Searching, Ok, NoSignal };

struct Status {
	State state{State::Idle};
	std::string wan;
	Service service{Service::None};
	std::string reason;  // why nothing is moved, for the web page
	Seconds since{0};
	std::optional<Seconds> last_change;

	bool operator==(const Status&) const = default;
};

[[nodiscard]] std::string_view state_text(State state);

class Outside {
public:
	virtual ~Outside() = default;
	virtual Situation look() = 0;
	virtual std::vector<PortResult> probe() = 0;  // takes some seconds
	virtual bool assign(const std::string& jack) = 0;
	virtual void remember(const Memory& memory, bool lasting) = 0;  // lasting: also over a reboot
	virtual Seconds now(Seconds fallback) { return fallback; }      // refreshed after blocking calls
};

struct Verdict {
	std::optional<std::string> move_to;
	Seconds patience{0};  // how long the present WAN jack has to be silent before
	std::string reason;   // when move_to is empty
};

// Which jack should take over, given that the WAN is down.
[[nodiscard]] Verdict judge(const Situation& situation, const std::vector<PortResult>& results, const Memory& memory);

class Watcher {
public:
	Watcher(Outside& outside, Memory memory, Seconds now) : outside_{outside}, memory_{std::move(memory)}, started_{now} { status_.since = now; }

	// Call at the start, after an event and when the returned time is over.
	// nullopt: nothing to do before the next event.
	std::optional<Seconds> step(Seconds now);
	[[nodiscard]] const Status& status() const { return status_; }

private:
	void show(State state, Seconds now, std::string reason = {});
	void note_links(const Situation& situation, Seconds now);
	std::optional<Seconds> working(const Situation& situation, Seconds now);
	std::optional<Seconds> test(const Situation& situation, Seconds now);
	Seconds back_off(Seconds now);

	Outside& outside_;
	Memory memory_;
	Status status_;
	Seconds started_;
	std::vector<Jack> jacks_;            // as last seen
	Seconds wan_changed_{0};             // the link of the WAN jack
	std::optional<Seconds> down_since_;  // no working WAN
	std::optional<Seconds> settling_since_;
	std::optional<Seconds> last_test_;  // its end
	Seconds next_test_{0};
	std::size_t failures_{0};
	std::size_t moves_{0};  // without a lasting success in between
	Seconds hold_until_{0};
	bool saved_{false};
};

}  // namespace wandetect

#include <algorithm>
#include <utility>

#include "mesh/engine.hpp"

namespace mesh {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

constexpr seconds kFirstHold{60};
constexpr seconds kLongestHold{600};
constexpr seconds kHoldSpread{60};
constexpr seconds kCalm{600};  // without a loop for so long after a block: start over with the short one
constexpr seconds kProbeSpread{10};
constexpr seconds kProbeAgain{60};
constexpr seconds kProbeAgainSpread{30};
constexpr seconds kVerifyAfter{5};
constexpr seconds kVerifySpread{10};
constexpr seconds kLongLookAfter{300};
constexpr seconds kLongLookSpread{60};
// Spanning tree anywhere behind the cable needs up to 50 s (20 s maximum age and
// twice 15 s forward delay) before it carries anything again.
constexpr seconds kReconverge{50};
constexpr int kLooks{2};  // after joining with a cable: a short one, later a long one

milliseconds random_time(std::minstd_rand& random, milliseconds longest) { return milliseconds{static_cast<std::int64_t>(random()) % longest.count()}; }

}  // namespace

UplinkState UplinkPolicy::update(const UplinkInputs& inputs, Time now) {
	const bool link = inputs.associated && inputs.four_address;
	// A probe result that comes together with a change was obtained before it.
	const bool changed = !link || link != had_link_ || inputs.cable_connected != had_cable_ || inputs.port_settling || inputs.loop_detected;
	had_link_ = link;
	had_cable_ = inputs.cable_connected;

	if (inputs.loop_detected) {
		// While blocked it is the echo of the same loop, or one we are not part of.
		if (now >= hold_until_) {
			const bool again = hold_ != seconds{0} && now - hold_until_ < kCalm;
			hold_ = again ? std::min(2 * hold_, kLongestHold) : kFirstHold;
			hold_jitter_ = random_time(random_, kHoldSpread);
		}
		hold_until_ = now + hold_ + hold_jitter_;
	}
	const bool blocked = hold_ != seconds{0} && now < hold_until_;

	if (changed || blocked) {
		same_network_.reset();
		denied_since_.reset();
		verify_at_.reset();
		looks_ = 0;
		next_probe_ = now + random_time(random_, kProbeSpread);
	} else if (inputs.cable_connected && inputs.cable_reaches_uplink && now >= next_probe_) {
		if (*inputs.cable_reaches_uplink) {
			same_network_ = true;
			denied_since_.reset();
			verify_at_.reset();
			looks_ = 0;
			next_probe_ = now + kProbeAgain + random_time(random_, kProbeAgainSpread);
		} else if (same_network_ != false) {
			if (!denied_since_) denied_since_ = now;
			// An interruption of the cable must not turn standby into a second way.
			const bool patient = same_network_ == true || looks_ == kLooks;
			if (!patient || now - *denied_since_ >= kReconverge) {
				same_network_ = false;
				denied_since_.reset();
				// Another agent at the other end of the cable may have asked at the same
				// moment, and each found the other one not connected. By then one is.
				if (looks_ == 0) verify_at_ = now + kVerifyAfter + random_time(random_, kVerifySpread);
				// Or a bridge there had closed its port, perhaps because of us.
				if (looks_ == 1) verify_at_ = now + kLongLookAfter + random_time(random_, kLongLookSpread);
			}
		}
	}
	if (verify_at_ && now >= *verify_at_) {
		verify_at_.reset();
		++looks_;
		same_network_.reset();
		next_probe_ = now;
	}

	wants_probe_ = false;
	if (!inputs.enabled) return state_ = UplinkState::off;
	if (blocked) return state_ = UplinkState::blocked;
	if (!link) return state_ = UplinkState::connecting;
	if (inputs.port_settling) return state_ = UplinkState::checking;
	if (!inputs.cable_connected || same_network_ == false) return state_ = UplinkState::active;
	// In standby ask again now and then: the far end of the cable may have been moved.
	wants_probe_ = now >= next_probe_;
	return state_ = same_network_ ? UplinkState::standby : UplinkState::checking;
}

}  // namespace mesh

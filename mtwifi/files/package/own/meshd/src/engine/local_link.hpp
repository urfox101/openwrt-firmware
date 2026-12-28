#pragma once
// How agent and controller send: over the abstraction layer, or through a queue
// when both run in one process, because the layer ignores its own messages.

#include <deque>
#include <functional>
#include <memory>
#include <utility>

#include "mesh/al.hpp"

namespace mesh {

struct LocalLink {
	static constexpr std::size_t kMaxQueue{256};

	std::deque<Received> to_agent, to_controller;
	bool agent_present{false};
	std::function<bool(const MacAddr&)> is_approved;  // empty once the controller is gone
	std::uint16_t mid{0};

	static void push(std::deque<Received>& queue, Received message) {
		if (queue.size() >= kMaxQueue) queue.pop_front();
		queue.push_back(std::move(message));
	}
};

class Messenger {
public:
	enum class Side { agent, controller };

	Messenger(AbstractionLayer& al, std::shared_ptr<LocalLink> link, Side side) : al_{al}, link_{std::move(link)}, side_{side} {}

	std::uint16_t send(const MacAddr& to, Cmdu cmdu, Time now, bool want_ack = false) {
		if (to != al_.al_mac()) return al_.send(to, std::move(cmdu), now, want_ack);
		if (!link_) return 0;
		if (cmdu.mid == 0) cmdu.mid = ++link_->mid == 0 ? ++link_->mid : link_->mid;
		const auto mid = cmdu.mid;
		LocalLink::push(side_ == Side::agent ? link_->to_controller : link_->to_agent, Received{std::move(cmdu), {}, to, to, false});
		return mid;
	}

	void ack(const Received& request, const std::vector<tlv::ErrorCode>& errors, Time now) {
		if (request.al_mac != al_.al_mac()) return al_.ack(request, errors, now);
		Cmdu cmdu{MessageType::ack, request.cmdu.mid, {}};
		for (const auto& error : errors) cmdu.add(error);
		send(request.al_mac, std::move(cmdu), now);
	}

	// What the other half has sent since the last call.
	[[nodiscard]] std::deque<Received> take() {
		if (!link_) return {};
		return std::exchange(side_ == Side::agent ? link_->to_agent : link_->to_controller, {});
	}

private:
	AbstractionLayer& al_;
	std::shared_ptr<LocalLink> link_;
	Side side_;
};

}  // namespace mesh

#pragma once
// Units joined by cables or radio links, in virtual time. Links lose, delay and
// reorder frames as told; the seed makes every run repeatable.

#include <deque>
#include <memory>
#include <optional>
#include <random>
#include <string>

#include "fake_radio.hpp"
#include "mesh/engine.hpp"

namespace sim {

using namespace std::chrono_literals;

inline BssConfig bss(const std::string& ssid, const std::string& key, bool fronthaul = true, bool backhaul = false) {
	return {ssid, Security::wpa2, key, fronthaul, backhaul};
}
inline const std::vector<BssConfig> kHome{bss("Home", "first password", true, true)};

inline wsc::DeviceDescription device(const std::string& name) {
	wsc::DeviceDescription description;
	description.manufacturer = "Maker";
	description.model_name = "EA0326GMP";
	description.device_name = name;
	return description;
}

class World;

class Unit : public Transport {
public:
	Unit(World& world, std::uint8_t number) : al_mac{mac(number)}, radio{number}, world_{world}, al{*this, al_mac, 1000U * number} {}

	MacAddr al_mac;
	FakeRadio radio;
	std::vector<Port> list;
	std::vector<Received> heard;  // only for units with neither of them
	std::vector<BssConfig> handed_over;
	int handovers{0};
	bool powered{true};

	[[nodiscard]] std::vector<Port> ports() const override { return list; }
	bool send(const std::string& port, const MacAddr& destination, std::uint16_t ether_type, ByteView payload) override;

private:
	World& world_;

public:
	AbstractionLayer al;
	std::unique_ptr<Agent> agent;
	std::unique_ptr<Controller> controller;

	[[nodiscard]] std::vector<Cmdu> take(MessageType type) {
		std::vector<Cmdu> found;
		for (const auto& message : heard)
			if (message.cmdu.type == type) found.push_back(message.cmdu);
		std::erase_if(heard, [type](const Received& message) { return message.cmdu.type == type; });
		return found;
	}
};

class World {
public:
	explicit World(std::uint32_t seed = 1) : dice{seed} {}

	Time now{std::chrono::hours{1}};
	double loss{0};
	std::chrono::milliseconds delay{2}, jitter{0}, step{100};
	std::mt19937 dice;
	std::vector<std::unique_ptr<Unit>> units;
	std::size_t frames{0};
	std::function<void(const Bytes&)> sniff;

	Unit& add() {
		units.push_back(std::make_unique<Unit>(*this, static_cast<std::uint8_t>(units.size() + 1)));
		auto& unit = *units.back();
		unit.al.on_message([&unit](const Received& message, Time time) {
			if (unit.controller) unit.controller->receive(message, time);
			if (unit.agent) unit.agent->receive(message, time);
			if (unit.controller || unit.agent) return;
			const auto type = message.cmdu.type;
			if (type == MessageType::operating_channel_report || type == MessageType::beacon_metrics_response ||
			    type == MessageType::client_steering_btm_report)
				unit.al.ack(message, {}, time);
			unit.heard.push_back(message);
		});
		unit.radio.on_event([this, &unit](const RadioEvent& event) {
			if (unit.agent) unit.agent->radio_event(event, now);
		});
		return unit;
	}
	wsc::RandomSource random() {
		return [this](std::span<std::uint8_t> out) {
			for (auto& octet : out) octet = static_cast<std::uint8_t>(dice());
		};
	}
	void start_agent(Unit& unit, std::optional<MacAddr> bound = std::nullopt) {
		Agent::Options options;
		options.device = device("unit " + std::to_string(unit.al_mac.octets[3]));
		options.controller = bound;
		options.ports = [&unit] { return unit.ports(); };
		options.local_controller = unit.controller.get();
		unit.agent = std::make_unique<Agent>(unit.al, unit.radio, options, random());
		unit.agent->on_configured([&unit](const MacAddr&, const std::vector<BssConfig>& networks) {
			unit.handed_over = networks;
			++unit.handovers;
		});
	}
	// With its own Wi-Fi, which already carries the networks.
	void start_controller(Unit& unit, const std::vector<BssConfig>& networks, std::vector<MacAddr> approved = {}, SteeringSettings steering = {},
	                      bool with_agent = true) {
		unit.agent.reset();
		unit.controller = std::make_unique<Controller>(unit.al, Controller::Options{device("main"), networks, std::move(approved), steering}, random());
		if (!with_agent) return;
		for (std::size_t r = 0; r < unit.radio.info.size(); ++r) unit.radio.set_networks(r, networks);
		start_agent(unit);
	}
	void connect(Unit& a, Unit& b, bool wireless = false) {
		const auto end = [&](Unit& unit, bool station) {
			Port port;
			port.name = "p" + std::to_string(unit.list.size());
			port.mac = mac(unit.al_mac.octets[3], 9, static_cast<std::uint8_t>(unit.list.size()));
			port.media_type = wireless ? 0x0108 : 0x0001;
			port.wireless = wireless;
			port.station = station;
			port.channel = wireless ? 36 : 0;
			unit.list.push_back(port);
			return End{&unit, port.name};
		};
		const auto first = end(a, false);
		links_.push_back({first, end(b, true)});
	}
	void at(Time time, std::function<void()> action) { queue_.emplace(time, std::move(action)); }

	void run(std::chrono::milliseconds duration) {
		const auto end = now + duration;
		while (now < end) {
			const auto next_tick = now + step;
			while (!queue_.empty() && queue_.begin()->first <= next_tick) {
				auto entry = queue_.extract(queue_.begin());
				now = std::max(now, entry.key());
				entry.mapped()();
			}
			now = next_tick;
			for (const auto& unit : units) {
				if (!unit->powered) continue;
				unit->al.tick(now);
				if (unit->agent) unit->agent->tick(now);
				if (unit->controller) unit->controller->tick(now);
			}
		}
	}

	// Multicast ends at the next unit, because the bridges do not pass it on.
	// Unicast is bridged along the shortest way.
	void transmit(Unit& from, const std::string& port, const MacAddr& destination, std::uint16_t ether_type, const Bytes& payload) {
		if (!from.powered) return;
		++frames;
		if (sniff && ether_type == kEtherType1905) sniff(payload);
		const auto out = std::ranges::find(from.list, port, &Port::name);
		if (destination.is_multicast()) {
			for (const auto& link : links_)
				for (const auto& [here, there] : {std::pair{link.first, link.second}, std::pair{link.second, link.first}})
					if (here.unit == &from && here.port == port) deliver(there, {there.port, destination, out->mac, ether_type, payload}, 1);
			return;
		}
		std::map<Unit*, std::pair<End, int>> reached{{&from, {{}, 0}}};
		std::map<Unit*, MacAddr> source;
		std::deque<Unit*> open{&from};
		while (!open.empty()) {
			auto* unit = open.front();
			open.pop_front();
			for (const auto& link : links_) {
				for (const auto& [here, there] : {std::pair{link.first, link.second}, std::pair{link.second, link.first}}) {
					if (here.unit != unit || reached.contains(there.unit) || !there.unit->powered) continue;
					reached.emplace(there.unit, std::pair{there, reached.at(unit).second + 1});
					source[there.unit] = unit == &from ? std::ranges::find(from.list, here.port, &Port::name)->mac : source[unit];
					open.push_back(there.unit);
				}
			}
		}
		for (const auto& [unit, way] : reached) {
			const bool owner = unit->al_mac == destination || std::ranges::find(unit->list, destination, &Port::mac) != unit->list.end();
			if (unit != &from && owner) deliver(way.first, {way.first.port, destination, source.at(unit), ether_type, payload}, way.second);
		}
	}

private:
	struct End {
		Unit* unit{nullptr};
		std::string port;
	};

	void deliver(const End& to, Frame frame, int hops) {
		for (int i = 0; i < hops; ++i)
			if (std::uniform_real_distribution<>{0, 1}(dice) < loss) return;
		const auto extra = jitter.count() == 0 ? 0 : static_cast<std::int64_t>(dice() % static_cast<std::uint32_t>(jitter.count()));
		at(now + delay * hops + std::chrono::milliseconds{extra}, [this, unit = to.unit, frame = std::move(frame)] {
			if (unit->powered) unit->al.receive(frame, now);
		});
	}

	std::vector<std::pair<End, End>> links_;
	std::multimap<Time, std::function<void()>> queue_;
};

inline bool Unit::send(const std::string& port, const MacAddr& destination, std::uint16_t ether_type, ByteView payload) {
	world_.transmit(*this, port, destination, ether_type, Bytes(payload.begin(), payload.end()));
	return true;
}

inline const NodeStatus* find(const std::vector<NodeStatus>& nodes, const MacAddr& al_mac) {
	const auto found = std::ranges::find(nodes, al_mac, &NodeStatus::al_mac);
	return found == nodes.end() ? nullptr : &*found;
}

}  // namespace sim

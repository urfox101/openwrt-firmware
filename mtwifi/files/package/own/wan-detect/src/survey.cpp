#include "survey.hpp"

#include <algorithm>
#include <tuple>

#include "json.hpp"

namespace wandetect {
namespace {

template <typename T>
bool contains(const std::vector<T>& list, const T& value) {
	return std::find(list.begin(), list.end(), value) != list.end();
}

Service service_of(const PortResult& result) {
	if (result.pppoe) return Service::Pppoe;
	return result.dhcp ? Service::Dhcp : Service::None;
}

}  // namespace

void Survey::add_port(std::string name, bool carrier, const Question& question) {
	PortResult result;
	result.name = std::move(name);
	result.carrier = carrier;
	results_.push_back(std::move(result));
	questions_.push_back(question);
}

std::optional<std::size_t> Survey::asked_by(std::uint32_t id, const Mac& client) const {
	for (std::size_t i{0}; i < questions_.size(); ++i) {
		if (questions_[i].id == id && questions_[i].mac == client) return i;
	}
	return std::nullopt;
}

void Survey::receive(std::size_t port, std::span<const std::uint8_t> frame) {
	if (port >= results_.size()) return;
	const Frame parsed{parse_frame(frame)};
	if (const auto* seen = std::get_if<SeenQuestion>(&parsed)) {
		if (const auto asker = asked_by(seen->id, seen->client)) results_[port].looped = results_[*asker].looped = true;
	}
	// An answer counts for the jack it came in at, whichever of them asked: a
	// switch in between may have flooded the question.
	if (const auto* offer = std::get_if<DhcpOffer>(&parsed)) {
		if (asked_by(offer->id, offer->client)) take(results_[port], *offer);
	}
	if (const auto* offer = std::get_if<PppoeOffer>(&parsed)) {
		if (!asked_by(offer->id, offer->to) || contains(own_.macs, offer->from)) return;
		auto& result = results_[port];
		result.pppoe = true;
		if (result.ac.empty()) result.ac = offer->ac;
	}
}

void Survey::take(PortResult& result, const DhcpOffer& offer) const {
	// Our own dnsmasq, seen through a satellite, a repeater or a loop. Repeaters
	// may change the MAC address, so the IP address decides as well.
	if (contains(own_.macs, offer.from) || contains(own_.addresses, offer.server) || contains(own_.addresses, offer.source)) return;
	if (result.dhcp && (result.gateway != 0 || offer.gateway == 0)) return;
	result.dhcp = true;
	result.server = offer.server;
	result.offer = offer.address;
	result.mask = offer.mask;
	result.gateway = offer.gateway;
	result.on_lan = std::any_of(own_.lan.begin(), own_.lan.end(), [&](const Network& lan) { return overlap(lan, {offer.address, offer.mask}); });
}

Choice choose(std::span<const PortResult> results, std::string_view current_wan) {
	const auto rank = [&](const PortResult& result) {
		return std::tuple{result.pppoe, !result.looped && !result.on_lan, result.gateway != 0, result.name == current_wan, result.name == kLabelledWan};
	};
	const PortResult* best{nullptr};
	std::size_t answers{0};
	for (const auto& result : results) {
		if (!result.answers()) continue;
		++answers;
		if (best == nullptr || rank(result) > rank(*best)) best = &result;
	}
	if (best == nullptr) return {};
	return {best->name, service_of(*best), answers == 1 && best->clear()};
}

std::string address_text(Ipv4 address) {
	if (address == 0) return {};
	std::string out;
	for (unsigned shift{32}; shift != 0; shift -= 8) {
		if (!out.empty()) out.push_back('.');
		out += std::to_string(address >> (shift - 8) & 0xFFU);
	}
	return out;
}

std::string_view service_text(Service service) {
	switch (service) {
		case Service::Dhcp:
			return "dhcp";
		case Service::Pppoe:
			return "pppoe";
		case Service::None:
			break;
	}
	return {};
}

std::string probe_json(std::span<const PortResult> results, const Choice& choice) {
	const auto boolean = [](bool value) { return value ? "true" : "false"; };
	std::string out{"{\"ports\":["};
	for (const auto& result : results) {
		if (out.back() == '}') out.push_back(',');
		out += "{\"name\":" + json_quote(result.name);
		out += std::string{",\"carrier\":"} + boolean(result.carrier);
		out += std::string{",\"dhcp\":"} + boolean(result.dhcp);
		out += ",\"server\":" + json_quote(address_text(result.server));
		out += ",\"offer\":" + json_quote(address_text(result.offer));
		out += ",\"mask\":" + json_quote(address_text(result.mask));
		out += ",\"gateway\":" + json_quote(address_text(result.gateway));
		out += std::string{",\"pppoe\":"} + boolean(result.pppoe);
		out += ",\"ac\":" + json_quote(result.ac) + "}";
	}
	out += "],\"wan\":" + (choice.port ? json_quote(*choice.port) : "null");
	out += ",\"type\":" + (choice.service != Service::None ? json_quote(service_text(choice.service)) : "null");
	out += std::string{",\"certain\":"} + boolean(choice.certain) + "}";
	return out;
}

}  // namespace wandetect

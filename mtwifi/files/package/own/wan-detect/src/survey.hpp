#pragma once
// Collects the answers of one test of all jacks and picks the one with the internet.

#include <optional>
#include <span>

#include "frames.hpp"

namespace wandetect {

enum class Service { None, Dhcp, Pppoe };

struct PortResult {
	std::string name;
	bool carrier{false};
	bool dhcp{false};
	Ipv4 server{0};
	Ipv4 offer{0};
	Ipv4 mask{0};
	Ipv4 gateway{0};
	bool pppoe{false};
	std::string ac;
	bool looped{false};  // a question of ours came out here and in elsewhere, or the reverse
	bool on_lan{false};  // offers an address of our own LAN: a second server there, or a network that cannot be routed

	[[nodiscard]] bool answers() const { return dhcp || pppoe; }
	// Good enough to act on without a person looking at it.
	[[nodiscard]] bool clear() const { return !looped && !on_lan && (pppoe || (dhcp && gateway != 0)); }
};

// What belongs to this router, so that it does not take itself for a provider.
struct OwnAddresses {
	std::vector<Mac> macs;
	std::vector<Ipv4> addresses;
	std::vector<Network> lan;  // empty while no jack is set up as WAN: then the LAN is the provider's network
};

class Survey {
public:
	Survey(OwnAddresses own) : own_{std::move(own)} {}

	void add_port(std::string name, bool carrier, const Question& question);
	// A frame that came in at this port, in the order of add_port().
	void receive(std::size_t port, std::span<const std::uint8_t> frame);
	[[nodiscard]] const std::vector<PortResult>& results() const { return results_; }

private:
	[[nodiscard]] std::optional<std::size_t> asked_by(std::uint32_t id, const Mac& client) const;
	void take(PortResult& result, const DhcpOffer& offer) const;

	OwnAddresses own_;
	std::vector<Question> questions_;
	std::vector<PortResult> results_;
};

struct Choice {
	std::optional<std::string> port;
	Service service{Service::None};
	bool certain{false};
};

[[nodiscard]] Choice choose(std::span<const PortResult> results, std::string_view current_wan);

[[nodiscard]] std::string address_text(Ipv4 address);  // empty for none
[[nodiscard]] std::string_view service_text(Service service);
[[nodiscard]] std::string probe_json(std::span<const PortResult> results, const Choice& choice);

}  // namespace wandetect

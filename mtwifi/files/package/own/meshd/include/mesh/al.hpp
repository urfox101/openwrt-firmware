#pragma once
// 1905 abstraction layer: discovery, relay, duplicate detection, delivery.

#include <deque>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <string>

#include "mesh/cmdu.hpp"
#include "mesh/tlv.hpp"
#include "mesh/transport.hpp"

namespace mesh {

struct Received {
	Cmdu cmdu;
	std::string port;
	MacAddr source;  // Ethernet source
	// Sender: from the AL MAC TLV when present, else the known owner of `source`,
	// else `source` itself. Not authenticated.
	MacAddr al_mac;
	bool relayed{false};
};

struct Neighbor {
	MacAddr al_mac;
	MacAddr interface_mac;
	std::string port;
	bool bridged{false};
	Time last_seen;
};

class AbstractionLayer {
public:
	using Handler = std::function<void(const Received&, Time)>;
	// A message that wanted an ack got none after all retries.
	using FailureHandler = std::function<void(const MacAddr& al_mac, const Cmdu&, Time)>;

	AbstractionLayer(Transport& transport, MacAddr al_mac, std::uint32_t seed);

	[[nodiscard]] const MacAddr& al_mac() const { return al_mac_; }
	void on_message(Handler handler) { handler_ = std::move(handler); }
	void on_failure(FailureHandler handler) { failure_ = std::move(handler); }

	// Each returns the message id. A nonzero cmdu.mid is kept, for replies.
	std::uint16_t send(const MacAddr& al_mac, Cmdu cmdu, Time now, bool want_ack = false);
	std::uint16_t send_relayed_multicast(Cmdu cmdu, Time now);
	// Relayed multicast followed by a unicast copy to every known device.
	std::uint16_t send_reliable_multicast(Cmdu cmdu, Time now);
	void ack(const Received& request, const std::vector<tlv::ErrorCode>& errors, Time now);

	void receive(const Frame& frame, Time now);
	// Sends discovery (every 60 s and at once for a new port), expires neighbours
	// after 70 s, repeats unacknowledged messages. Call at least every 200 ms.
	void tick(Time now);

	[[nodiscard]] std::vector<Neighbor> neighbors() const;
	[[nodiscard]] std::optional<MacAddr> owner(const MacAddr& address) const;
	[[nodiscard]] bool has_neighbor(const MacAddr& al_mac) const;
	// Remember a device that is not a direct neighbour, e.g. from its search message.
	void learn(const MacAddr& al_mac, const MacAddr& via_source, const std::string& port, Time now);
	// Devices we belong together with. When a table is full, others make room.
	void protect(const MacAddr& al_mac, bool wanted);

private:
	struct Seen {
		MacAddr origin;  // AL MAC where known: the Ethernet source changes with every relay
		std::uint16_t mid;
		std::uint16_t type;
		auto operator<=>(const Seen&) const = default;
	};
	struct Pending {
		Cmdu cmdu;
		Time next;
		int retries;
	};
	struct Device {
		MacAddr address;  // where unicast goes
		MacAddr alias;    // Ethernet source of its last message that was not relayed
		std::string port;
		Time last_seen;
	};
	using PendingKey = std::pair<MacAddr, std::uint16_t>;

	struct SeenState {
		Time at;
		bool relayed{false};
	};
	enum class SeenResult { fresh, relay_only, drop };
	std::uint16_t next_mid();
	bool transmit(const std::string& port, const MacAddr& destination, const Cmdu& cmdu, bool relay);
	void transmit_to(const MacAddr& al_mac, const Cmdu& cmdu);
	SeenResult duplicate(const Seen& key, bool wants_relay, Time now);
	void discover(const Port& port, Time now);
	void note_neighbor(const Frame& frame, const MacAddr& al_mac, const MacAddr& interface_mac, Time now);
	void note_lldp(const Frame& frame, Time now);
	// `relayed`: `source` may be somebody else who passed the message on.
	void remember(const MacAddr& al_mac, const MacAddr& source, const std::string& port, bool relayed, Time now);
	void update_ports(Time now);
	void expire(Time now);
	void repeat_unacknowledged(Time now);

	Transport& transport_;
	MacAddr al_mac_;
	std::uint16_t mid_;
	Handler handler_;
	FailureHandler failure_;
	Reassembler reassembler_;
	std::map<Seen, SeenState> seen_;
	std::map<std::pair<MacAddr, std::string>, Neighbor> neighbors_;
	std::map<std::pair<MacAddr, std::string>, Time> lldp_seen_;
	std::map<MacAddr, Device> devices_;
	std::set<MacAddr> protected_;
	std::map<PendingKey, Pending> pending_;
	std::map<std::string, Port> known_ports_;
	MacAddr relayed_source_;  // while a relayed message is being handled
	Time next_discovery_{};
};

[[nodiscard]] Bytes encode_lldp(const MacAddr& al_mac, const MacAddr& port_mac);
struct LldpInfo {
	MacAddr al_mac;
	MacAddr port_mac;
};
[[nodiscard]] std::optional<LldpInfo> decode_lldp(ByteView payload);

}  // namespace mesh

#pragma once
// 1905 control messages: header, TLV list, fragments.

#include <map>
#include <optional>
#include <vector>

#include "mesh/bytes.hpp"
#include "mesh/types.hpp"

namespace mesh {

enum class MessageType : std::uint16_t {
	topology_discovery = 0x0000,
	topology_notification = 0x0001,
	topology_query = 0x0002,
	topology_response = 0x0003,
	link_metric_query = 0x0005,
	link_metric_response = 0x0006,
	autoconfig_search = 0x0007,
	autoconfig_response = 0x0008,
	autoconfig_wsc = 0x0009,
	autoconfig_renew = 0x000A,
	push_button_event = 0x000B,
	push_button_join = 0x000C,
	ack = 0x8000,
	ap_capability_query = 0x8001,
	ap_capability_report = 0x8002,
	policy_config_request = 0x8003,
	channel_preference_query = 0x8004,
	channel_preference_report = 0x8005,
	channel_selection_request = 0x8006,
	channel_selection_response = 0x8007,
	operating_channel_report = 0x8008,
	client_capability_query = 0x8009,
	client_capability_report = 0x800A,
	ap_metrics_query = 0x800B,
	ap_metrics_response = 0x800C,
	sta_metrics_query = 0x800D,
	sta_metrics_response = 0x800E,
	beacon_metrics_query = 0x8011,
	beacon_metrics_response = 0x8012,
	client_steering_request = 0x8014,
	client_steering_btm_report = 0x8015,
	client_association_control = 0x8016,
};

struct Tlv {
	std::uint8_t type{0};
	Bytes value;
	bool operator==(const Tlv&) const = default;
};

struct Cmdu {
	MessageType type{};
	std::uint16_t mid{0};  // filled in by the abstraction layer for new messages
	std::vector<Tlv> tlvs;

	// T is a struct of tlv.hpp.
	template <class T>
	Cmdu& add(const T& content) {
		tlvs.push_back(Tlv{T::kType, content.encode()});
		return *this;
	}
	// First TLV of that type that decodes; nullopt when absent or malformed.
	template <class T>
	[[nodiscard]] std::optional<T> find() const {
		for (const auto& tlv : tlvs)
			if (tlv.type == T::kType)
				if (auto content = T::decode(tlv.value)) return content;
		return std::nullopt;
	}
	template <class T>
	[[nodiscard]] std::vector<T> all() const {
		std::vector<T> found;
		for (const auto& tlv : tlvs)
			if (tlv.type == T::kType)
				if (auto content = T::decode(tlv.value)) found.push_back(std::move(*content));
		return found;
	}
	bool operator==(const Cmdu&) const = default;
};

inline constexpr std::size_t kMaxCmduSize{1500};

// One or more Ethernet payloads, split at TLV borders (inside a TLV only when it
// alone is too long), each with its own header; end-of-message only in the last.
[[nodiscard]] std::vector<Bytes> encode(const Cmdu& cmdu, bool relay);

struct CmduHeader {
	MessageType type{};
	std::uint16_t mid{0};
	std::uint8_t fragment{0};
	bool last{true};
	bool relay{false};
};
[[nodiscard]] std::optional<CmduHeader> decode_header(ByteView payload);

// Joins fragments by octets and then parses, which accepts both ways of splitting.
// Bounded: 1 s, 16 messages at a time, 64 KiB each.
class Reassembler {
public:
	std::optional<Cmdu> add(const MacAddr& source, ByteView payload, Time now);

private:
	friend class AbstractionLayer;  // relays the fragments as they came
	struct Key {
		MacAddr source;
		std::uint16_t type;
		std::uint16_t mid;
		auto operator<=>(const Key&) const = default;
	};
	struct Partial {
		Time started;
		std::map<std::uint8_t, Bytes> parts;
		std::optional<std::uint8_t> last;
		std::size_t size{0};
	};
	std::map<Key, Partial> partials_;
	std::vector<Bytes> fragments_;  // payloads of the message returned last
};

}  // namespace mesh

#include "requests.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace mesh::mtwifi {
namespace {

constexpr std::size_t kMaxTargets{8};
constexpr std::uint32_t kBtmTimeoutSeconds{5};

template <typename T>
void append(Bytes& out, const T& value) {
	const auto* first = reinterpret_cast<const std::uint8_t*>(&value);
	out.insert(out.end(), first, first + sizeof(T));
}

template <typename T>
std::optional<T> load(ByteView data) {
	if (data.size() < sizeof(T)) return std::nullopt;
	T value;
	std::memcpy(&value, data.data(), sizeof(T));
	return value;
}

void copy(const MacAddr& mac, std::uint8_t (&out)[6]) { std::copy(mac.octets.begin(), mac.octets.end(), out); }

unsigned flag(std::uint8_t value, unsigned bit) { return value != 0 ? 1U << bit : 0U; }
unsigned streams(std::uint8_t count, unsigned max) { return std::clamp<unsigned>(count, 1, max) - 1; }

void neighbor(Bytes& out, const BtmTarget& target) {
	const bool ghz5{target.channel > 14};
	// Reachable, same security and key authority unknown, HT and on 5 GHz VHT.
	const std::uint32_t info{0x3U | 1U << 2U | 1U << 11U | (ghz5 ? 1U << 12U : 0U)};
	out.insert(out.end(), {52, 16});
	out.insert(out.end(), target.bssid.octets.begin(), target.bssid.octets.end());
	append(out, info);
	out.push_back(target.op_class != 0 ? target.op_class : op_class_20mhz(target.channel));
	out.push_back(target.channel);
	out.push_back(ghz5 ? 9 : 7);         // PHY type VHT or HT
	out.insert(out.end(), {3, 1, 255});  // highest preference
}

struct ClassChannels {
	std::uint8_t op_class;
	std::array<std::uint8_t, 13> channels;
};
// Global operating classes; centre channels from 128 on.
constexpr ClassChannels kClasses[]{
    {81, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}},
    {82, {14}},
    {83, {1, 2, 3, 4, 5, 6, 7, 8, 9}},
    {84, {5, 6, 7, 8, 9, 10, 11, 12, 13}},
    {115, {36, 40, 44, 48}},
    {116, {36, 44}},
    {117, {40, 48}},
    {118, {52, 56, 60, 64}},
    {119, {52, 60}},
    {120, {56, 64}},
    {121, {100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144}},
    {122, {100, 108, 116, 124, 132, 140}},
    {123, {104, 112, 120, 128, 136, 144}},
    {124, {149, 153, 157, 161}},
    {125, {149, 153, 157, 161, 165, 169}},
    {126, {149, 157}},
    {127, {153, 161}},
    {128, {42, 58, 106, 122, 138, 155}},
    {129, {50, 114}},
};

}  // namespace

Bytes query(abi::Query what, std::uint32_t ifindex) {
	abi::WappRequest request{};
	request.id = static_cast<std::uint8_t>(what);
	request.ifindex = ifindex;
	Bytes out;
	append(out, request);
	return out;
}

Bytes btm_frame(const BtmRequest& request) {
	const auto count = std::min(request.targets.size(), kMaxTargets);
	const unsigned mode{(count != 0 ? 1U : 0U) | (request.abridged ? 2U : 0U) | (request.disassociation_imminent ? 4U : 0U)};
	// The timer on the air counts beacon intervals of 100 time units.
	const unsigned timer{request.disassociation_imminent ? (request.disassociation_timer + 99U) / 100U : 0U};
	Bytes out{static_cast<std::uint8_t>(mode), static_cast<std::uint8_t>(timer), static_cast<std::uint8_t>(timer >> 8U), 255};
	for (std::size_t i{0}; i < count; ++i) neighbor(out, request.targets[i]);
	return out;
}

std::optional<Bytes> btm_command(const BtmRequest& request, std::uint32_t ifindex, std::uint8_t token) {
	if (request.station.is_zero() || request.station.is_multicast() || token == 0) return std::nullopt;
	const auto usable = [](const BtmTarget& target) { return !target.bssid.is_zero() && !target.bssid.is_multicast() && target.channel != 0; };
	if (!std::all_of(request.targets.begin(), request.targets.end(), usable)) return std::nullopt;
	const auto frame = btm_frame(request);
	static_assert(4 + kMaxTargets * 18 <= abi::kMaxBtmLength);
	abi::RawBtmRequest raw{};
	raw.ifindex = ifindex;
	copy(request.station, raw.station);
	raw.token = token;
	raw.timeout_seconds = kBtmTimeoutSeconds;
	raw.length = static_cast<std::uint32_t>(frame.size());
	Bytes out;
	append(out, abi::CommandHeader{abi::kWnmSendRawBtm, static_cast<std::uint32_t>(sizeof(raw) + frame.size())});
	append(out, raw);
	out.insert(out.end(), frame.begin(), frame.end());
	return out;
}

std::optional<Bytes> beacon_command(const BeaconRequest& request) {
	if (request.station.is_zero() || request.station.is_multicast() || request.ssid.size() > 32) return std::nullopt;
	// 255 stands for a list of channels, which we do not have; 0 is the whole class.
	const std::uint8_t channel{request.channel == 255 ? std::uint8_t{0} : request.channel};
	const std::uint8_t op_class{request.op_class != 0 ? request.op_class : op_class_20mhz(channel)};
	if (op_class == 0) return std::nullopt;
	abi::BeaconRequest raw{};
	copy(request.station, raw.station);
	raw.op_class = op_class;
	raw.channel = channel;
	raw.duration = channel == 0 ? 20 : 50;
	raw.random_interval = 0;
	if (request.bssid.is_zero()) {
		std::fill(std::begin(raw.bssid), std::end(raw.bssid), std::uint8_t{0xFF});
	} else {
		copy(request.bssid, raw.bssid);
	}
	raw.mode = 0;  // active when the station can, else passive
	raw.ssid_length = static_cast<std::uint8_t>(request.ssid.size());
	std::copy(request.ssid.begin(), request.ssid.end(), raw.ssid);
	raw.timeout_seconds = 5;
	raw.detail = 1;  // on the air 0: signal and BSSID only, no copies of the beacon
	Bytes out;
	append(out, abi::CommandHeader{abi::kRrmSendBeaconRequest, sizeof(raw)});
	append(out, raw);
	return out;
}

Bytes ht_caps(ByteView driver) {
	const auto caps = load<abi::HtCaps>(driver);
	if (!caps || caps->tx_streams == 0) return {};
	return {static_cast<std::uint8_t>(streams(caps->tx_streams, 4) << 6U | streams(caps->rx_streams, 4) << 4U | flag(caps->short_gi_20, 3) |
	                                  flag(caps->short_gi_40, 2) | flag(caps->ht40, 1))};
}

Bytes vht_caps(ByteView driver) {
	const auto caps = load<abi::VhtCaps>(driver);
	if (!caps || caps->tx_streams == 0) return {};
	return {caps->tx_mcs[1],
	        caps->tx_mcs[0],
	        caps->rx_mcs[1],
	        caps->rx_mcs[0],
	        static_cast<std::uint8_t>(streams(caps->tx_streams, 8) << 5U | streams(caps->rx_streams, 8) << 2U | flag(caps->short_gi_80, 1) |
	                                  flag(caps->short_gi_160, 0)),
	        static_cast<std::uint8_t>(flag(caps->vht8080, 7) | flag(caps->vht160, 6) | flag(caps->su_beamformer, 5) | flag(caps->mu_beamformer, 4))};
}

Bytes he_caps(ByteView driver) {
	const auto caps = load<abi::Wifi6Caps>(driver);
	if (!caps || caps->count == 0) return {};
	const auto& ap = caps->roles[0];
	if (ap.mcs_length == 0 || ap.mcs_length > sizeof(ap.mcs) || ap.tx_streams == 0) return {};
	Bytes out{ap.mcs_length};
	out.insert(out.end(), ap.mcs, ap.mcs + ap.mcs_length);
	out.push_back(static_cast<std::uint8_t>(streams(ap.tx_streams, 8) << 5U | streams(ap.rx_streams, 8) << 2U | flag(ap.he8080, 1) | flag(ap.he160, 0)));
	out.push_back(static_cast<std::uint8_t>(flag(ap.su_beamformer, 7) | flag(ap.mu_beamformer, 6) | flag(ap.ul_mimo, 5) | flag(ap.ul_mimo_ofdma, 4) |
	                                        flag(ap.dl_mimo_ofdma, 3) | flag(ap.ul_ofdma, 2) | flag(ap.dl_ofdma, 1)));
	return out;
}

std::vector<OperatingClass> operating_classes(ByteView driver, std::int8_t eirp_dbm) {
	const auto info = load<abi::OperatingClasses>(driver);
	if (!info) return {};
	std::vector<OperatingClass> out;
	for (std::size_t i{0}; i < std::min<std::size_t>(info->count, std::size(info->classes)); ++i) {
		const auto& entry = info->classes[i];
		const auto known = std::find_if(std::begin(kClasses), std::end(kClasses), [&](const auto& item) { return item.op_class == entry.op_class; });
		const auto listed = std::min<std::size_t>(entry.count, std::size(entry.channels));
		if (known == std::end(kClasses) || listed == 0) continue;
		OperatingClass result{entry.op_class, eirp_dbm, {}};
		for (const auto channel : known->channels) {
			if (channel != 0 && std::find(entry.channels, entry.channels + listed, channel) == entry.channels + listed) result.non_operable.push_back(channel);
		}
		out.push_back(std::move(result));
	}
	return out;
}

}  // namespace mesh::mtwifi

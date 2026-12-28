#include "platform/backhaul.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <utility>

namespace mesh::platform {
namespace {
constexpr std::string_view kLetters{"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"};
constexpr std::size_t kKeyLength{63};
constexpr std::chrono::seconds kFirstWait{30}, kMaxWait{3600};

bool enabled_radio(const UciSection& section, Band band) {
	return section.type == "wifi-device" && section.get("band") == (band == Band::ghz5 ? "5g" : "2g") && !section.flag("disabled", false);
}

bool fixed_channel(const UciSection& radio, Band band) {
	const auto text = radio.get("channel");
	std::uint8_t channel{0};  // "auto" is not a number
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), channel);
	if (error != std::errc{} || end != text.data() + text.size() || op_class_20mhz(channel) == 0) return false;
	return band == Band::ghz5 ? channel > 14 && (channel < 52 || channel > 144) : channel <= 14;
}
}  // namespace

BssConfig make_backhaul(const MacAddr& al_mac, const wsc::RandomSource& random) {
	std::array<char, 12> name{};
	std::snprintf(name.data(), name.size(), "mesh-%02x%02x%02x", al_mac.octets[3], al_mac.octets[4], al_mac.octets[5]);
	BssConfig network{name.data(), Security::wpa2, {}, false, true};
	// Values above the last full round would make some letters more likely.
	constexpr std::size_t kUsable{256 - 256 % kLetters.size()};
	std::array<std::uint8_t, 64> octets{};
	while (network.key.size() < kKeyLength) {
		random(octets);
		for (const auto octet : octets) {
			if (octet < kUsable && network.key.size() < kKeyLength) network.key += kLetters[octet % kLetters.size()];
		}
	}
	return network;
}

std::string backhaul_text(const BssConfig& network) { return network.ssid + "\n" + network.key + "\n"; }

std::optional<BssConfig> parse_backhaul(std::string_view text) {
	const auto first = text.find('\n');
	if (first == std::string_view::npos || !text.ends_with('\n') || first + 1 == text.size()) return std::nullopt;
	BssConfig network{std::string{text.substr(0, first)}, Security::wpa2, std::string{text.substr(first + 1, text.size() - first - 2)}, false, true};
	return usable(network) ? std::optional{std::move(network)} : std::nullopt;
}

BackhaulPlace find_backhaul_place(const UciPackage& wireless, Band band) {
	const auto radio = std::ranges::find_if(wireless.sections, [band](const UciSection& section) { return enabled_radio(section, band); });
	if (radio == wireless.sections.end()) return {{}, "無線回程要用的頻段沒有開啟。"};
	if (fixed_channel(*radio, band)) return {radio->name, {}};
	return {{}, band == Band::ghz5 ? "無線回程要先把 Wi-Fi 設成固定頻道（36 到 48 或 149 以上）。" : "無線回程要先把 2.4 GHz Wi-Fi 設成固定頻道。"};
}

std::vector<std::string> radios_with_backhaul(const UciPackage& wireless) {
	std::vector<std::string> result;
	for (const auto& section : wireless.sections) {
		// 1: only for other units, see role_name() of the driver module.
		if (!section.name.starts_with("meshd_") || section.get("mode") != "ap" || section.get("multi_ap") != "1" || section.flag("disabled", false)) continue;
		result.push_back(section.get("device"));
	}
	return result;
}

void BackhaulOffer::want(Wish wish) {
	// What was switched off vanishes from the settings, which is no new wish.
	for (const auto& [device, networks] : wish_) {
		if (networks.empty()) wish.try_emplace(device);
	}
	if (wish == wish_) return;
	wish_ = std::move(wish);
	pending_ = !wish_.empty();
	next_try_.reset();
	wait_ = {};
}

void BackhaulOffer::retry(Time now) {
	wait_ = std::clamp(wait_ * 2, kFirstWait, kMaxWait);
	next_try_ = now + wait_;
	pending_ = true;
}

void BackhaulOffer::finished(bool ok, Time now) {
	if (!std::exchange(running_, false) || pending_) return;
	if (ok) {
		wait_ = {};
		return;
	}
	log(LogLevel::error, "無法變更無線回程的網路，稍後再試");
	retry(now);
}

void BackhaulOffer::tick(Time now) {
	if (!pending_ || (next_try_ && now < *next_try_)) return;
	std::map<MacAddr, std::vector<BssConfig>> networks;
	const auto radios = radio_.radios();
	for (const auto& [device, wanted] : wish_) {
		const auto radio = std::ranges::find(radios, device, &RadioInfo::name);
		// While Wi-Fi is starting there is none yet.
		if (radio == radios.end()) return retry(now);
		networks[radio->ruid] = wanted;
	}
	pending_ = false;
	running_ = true;
	if (radio_.apply(networks)) return;
	running_ = false;
	log(LogLevel::error, "無法變更無線回程的網路，稍後再試");
	retry(now);
}

}  // namespace mesh::platform

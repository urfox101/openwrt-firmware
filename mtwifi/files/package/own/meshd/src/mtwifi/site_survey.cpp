#include "site_survey.hpp"

#include <algorithm>

namespace mesh::mtwifi {
namespace {

constexpr std::size_t kNumberWidth{4}, kChannelWidth{4};
constexpr std::size_t kNameWidth{33};  // one more than the longest name
constexpr std::size_t kBssidWidth{17};
constexpr std::size_t kNameAt{kNumberWidth + kChannelWidth}, kBssidAt{kNameAt + kNameWidth}, kRecord{kBssidAt + kBssidWidth};
constexpr std::size_t kSecurityAt{kRecord + 3};

// Digits, then only spaces up to the end of the column.
std::optional<unsigned> number_in(std::string_view column) {
	const auto digits = std::min(column.find(' '), column.size());
	if (digits == 0 || digits > 3 || column.find_first_not_of(' ', digits) != std::string_view::npos) return std::nullopt;
	unsigned value{0};
	for (const char c : column.substr(0, digits)) {
		if (c < '0' || c > '9') return std::nullopt;
		value = value * 10 + static_cast<unsigned>(c - '0');
	}
	return value;
}

std::optional<SurveyEntry> record_at(std::string_view text) {
	if (text.size() <= kRecord || text[kBssidAt - 1] != ' ' || text[kRecord] != ' ') return std::nullopt;
	const auto number = number_in(text.substr(0, kNumberWidth));
	const auto channel = number_in(text.substr(kNumberWidth, kChannelWidth));
	const auto bssid = MacAddr::parse(text.substr(kBssidAt, kBssidWidth));
	if (!number || *number >= kMaxSurveyEntries || !channel || *channel == 0 || *channel > 255 || !bssid) return std::nullopt;
	auto name = text.substr(kNameAt, kNameWidth);
	name = name.substr(0, name.find_last_not_of(' ') + 1);  // npos + 1 is 0
	const bool wpa2{text.substr(std::min(kSecurityAt, text.size())).starts_with("WPA2PSK/AES ")};
	return SurveyEntry{*number, static_cast<std::uint8_t>(*channel), *bssid, std::string{name}, wpa2};
}

}  // namespace

std::vector<SurveyEntry> parse_site_survey(std::string_view text) {
	text = text.substr(0, kMaxSurveyText);
	std::vector<SurveyEntry> entries;
	while (!text.empty() && entries.size() < kMaxSurveyEntries) {
		const auto entry = record_at(text);
		if (entry) entries.push_back(*entry);
		// A name may contain a line end: look for that of the record behind it.
		const auto end = text.find('\n', entry ? kRecord : 0);
		if (end == std::string_view::npos) break;
		text.remove_prefix(end + 1);
	}
	return entries;
}

std::optional<std::uint8_t> channel_of(const std::vector<SurveyEntry>& entries, const MacAddr& bssid) {
	std::optional<std::uint8_t> channel;
	for (const auto& entry : entries) {
		if (entry.bssid != bssid) continue;
		if (channel && *channel != entry.channel) return std::nullopt;
		channel = entry.channel;
	}
	return channel;
}

std::string shown_name(std::string_view ssid) {
	constexpr std::size_t kShownOctets{14};
	constexpr std::string_view kDigits{"0123456789ABCDEF"};
	if (std::all_of(ssid.begin(), ssid.end(), [](char c) { return c >= 0x20 && c <= 0x7E; })) {
		return std::string{ssid.substr(0, ssid.find_last_not_of(' ') + 1)};
	}
	std::string out{"0x"};
	for (const char c : ssid.substr(0, kShownOctets)) {
		const auto octet = static_cast<unsigned char>(c);
		out += kDigits[octet >> 4U];
		out += kDigits[octet & 15U];
	}
	return out;
}

}  // namespace mesh::mtwifi

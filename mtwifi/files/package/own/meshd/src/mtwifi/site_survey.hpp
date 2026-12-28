#pragma once
// What "iwpriv <interface> get_site_survey" prints: one record per access point,
// the strongest first, with columns of a fixed width.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "mesh/types.hpp"

namespace mesh::mtwifi {

inline constexpr std::size_t kMaxSurveyEntries{64};  // size of the driver's table
inline constexpr std::size_t kMaxSurveyText{16 * 1024};

struct SurveyEntry {
	std::size_t number{0};  // position in the table; the output ends early when its buffer is full
	std::uint8_t channel{0};
	MacAddr bssid;
	std::string name{};  // as printed, empty when hidden; anybody nearby can choose it
	bool wpa2{false};    // with a password, and nothing older or newer

	friend bool operator==(const SurveyEntry&, const SurveyEntry&) = default;
};

[[nodiscard]] std::vector<SurveyEntry> parse_site_survey(std::string_view text);
// Nullopt when it was not seen or on more than one channel.
[[nodiscard]] std::optional<std::uint8_t> channel_of(const std::vector<SurveyEntry>& entries, const MacAddr& bssid);

// How the driver prints a network name: others than printable ASCII in hexadecimal.
[[nodiscard]] std::string shown_name(std::string_view ssid);

}  // namespace mesh::mtwifi

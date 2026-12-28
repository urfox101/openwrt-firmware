#pragma once
// Output of "iwpriv <interface> get_site_survey" as the driver writes it.

#include <string>

#include "mesh/types.hpp"

namespace mesh::test {

inline std::string column(std::string text, std::size_t width) {
	if (text.size() < width) text.resize(width, ' ');
	return text;
}

inline std::string survey_head(int total) {
	return "rax0      get_site_survey:\nTotal=" + column(std::to_string(total), 4) + "\n" + column("No", 4) + column("Ch", 4) + column("SSID", 33) +
	       column("BSSID", 20) + column("Security", 23) + "Rssi    Siganl(%)W-Mode      ExtCH  NT SSID_Len WPS DPID BcnRept   \n";
}

// Seen on the device with an argument behind the last record.
inline constexpr const char* kSurveyPastTheEnd{"rax0      get_site_survey:\n\n"};

inline std::string survey_record(int number, int channel, const std::string& name, const MacAddr& bssid, const std::string& security = "WPA2PSK/AES") {
	return column(std::to_string(number), 4) + column(std::to_string(channel), 4) + column(name, 33) + column(bssid.str(), 20) + column(security, 23) +
	       "200     89       11a/n/ac   NONE   In 4        NO      NO     \n";
}

}  // namespace mesh::test

#pragma once
// Finds modems among the USB devices.

#include <string>
#include <string_view>
#include <vector>

namespace mobilenet {

struct Found {
	std::string kind;  // net: a router of its own, which gives us an address; mbim; unknown: no support
	std::string device;
	std::string control;
	std::string driver;
	std::string name;
	std::string id;
};

[[nodiscard]] std::vector<Found> detect(const std::string& sys);
[[nodiscard]] std::string to_json(const std::vector<Found>& found);
[[nodiscard]] std::string json_text(std::string_view text);

}  // namespace mobilenet

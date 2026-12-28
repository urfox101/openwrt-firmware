#include "mesh/types.hpp"

#include <algorithm>
#include <cstdio>

namespace mesh {
namespace {
void (*log_sink)(LogLevel, const std::string&) = nullptr;
}

void set_log_sink(void (*sink)(LogLevel, const std::string&)) { log_sink = sink; }

void log(LogLevel level, const std::string& message) {
	if (log_sink != nullptr) {
		log_sink(level, message);
	} else if (level != LogLevel::debug) {
		std::fprintf(stderr, "meshd: %s\n", message.c_str());
	}
}

bool usable(const BssConfig& network) {
	const auto control = [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; };
	if (network.ssid.empty() || network.ssid.size() > 32 || std::ranges::any_of(network.ssid, control)) return false;
	if (!network.fronthaul && !network.backhaul) return false;
	const auto& key = network.key;
	const bool ascii{std::ranges::all_of(key, [](char c) { return c >= 0x20 && c <= 0x7E; })};
	if (ascii && key.size() >= 8 && key.size() <= 63) return true;
	return network.security == Security::wpa2 && key.size() == 64 && key.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
}

std::uint8_t dbm_to_rcpi(int dbm) { return static_cast<std::uint8_t>(std::clamp((dbm + 110) * 2, 0, 220)); }

int rcpi_to_dbm(std::uint8_t rcpi) { return std::min<int>(rcpi, 220) / 2 - 110; }

std::uint8_t op_class_20mhz(std::uint8_t channel) {
	if (channel >= 1 && channel <= 13) return 81;
	if (channel >= 36 && channel <= 48 && channel % 4 == 0) return 115;
	if (channel >= 52 && channel <= 64 && channel % 4 == 0) return 118;
	if (channel >= 100 && channel <= 144 && channel % 4 == 0) return 121;
	if (channel >= 149 && channel <= 165 && channel % 4 == 1) return 125;
	return 0;
}

}  // namespace mesh

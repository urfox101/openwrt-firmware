#include "platform/bridge_guard.hpp"

#include <string_view>

#include "platform/config.hpp"
#include "platform/netlink.hpp"
#include "platform/process.hpp"
#include "platform/system.hpp"

namespace mesh::platform {
namespace {

// Frames for the device itself take the input path, so our sockets on the ports
// still see everything. "add" first makes the deletion work without a table.
constexpr std::string_view kRemove{
    "add table bridge meshd\n"
    "delete table bridge meshd\n"
    "add table bridge meshd_uplink\n"
    "delete table bridge meshd_uplink\n"};
constexpr std::string_view kInstall{
    "add table bridge meshd\n"
    "delete table bridge meshd\n"
    "table bridge meshd {\n"
    "	chain forward {\n"
    "		type filter hook forward priority -200; policy accept;\n"
    "		ether daddr 01:80:c2:00:00:13 ether type 0x893a drop\n"
    "		ether daddr 01:80:c2:00:00:0e ether type 0x88cc drop\n"
    "	}\n"
    "}\n"};

bool nft(std::string_view rules) {
	auto process = Process::start({"/usr/sbin/nft", "-f", "-"}, rules);
	return process && process->wait(std::chrono::seconds{5}) == 0;
}

}  // namespace

bool install_bridge_guard() { return nft(kInstall); }

void clean_up_bridge() {
	const auto wireless = read_uci_file("/etc/config/wireless");
	if (!wireless || !repeater_active(*wireless)) {
		for (const auto* interface : {"apcli0", "apclix0"}) {
			if (in_bridge("br-lan", interface) && !leave_bridge(interface)) {
				log(LogLevel::error, std::string{"無法把 "} + interface + " 移出橋接");
			}
			// Clear any 169.254.x.y/32 probe address left behind by a crash during arping.
			if (auto flush = Process::start({"/sbin/ip", "addr", "flush", "dev", interface, "to", "169.254.0.0/16"}, {})) {
				flush->wait(std::chrono::seconds{2});
			}
		}
	}
	if (!nft(kRemove)) log(LogLevel::warning, "無法移除 nftables 規則");
}

}  // namespace mesh::platform

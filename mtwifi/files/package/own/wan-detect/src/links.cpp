#include "links.hpp"

#include <ifaddrs.h>
#include <linux/if_link.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netpacket/packet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <fstream>

namespace wandetect {
namespace {

constexpr int kMaxMessages{64};

std::uint64_t read_number(const std::string& path) {
	std::uint64_t value{0};
	std::ifstream file{path};
	file >> value;  // stays 0 when the file cannot be read, as for "carrier" of a device that is down
	return file ? value : 0;
}

Ipv4 to_ipv4(const sockaddr* address) {
	sockaddr_in in{};
	if (address == nullptr || address->sa_family != AF_INET) return 0;
	std::memcpy(&in, address, sizeof in);
	return ntohl(in.sin_addr.s_addr);
}

template <typename T>
bool copy_at(std::span<const char> data, std::size_t offset, T& out) {
	if (offset > data.size() || data.size() - offset < sizeof(T)) return false;
	std::memcpy(&out, data.data() + offset, sizeof(T));
	return true;
}

// Link messages of the bridge code (spanning tree, every state of every port) and
// of the Wi-Fi driver (up to one per probe request) say nothing about a cable.
bool noise(std::span<const char> message) {
	ifinfomsg link{};
	if (!copy_at(message, NLMSG_HDRLEN, link)) return true;
	if (link.ifi_family != AF_UNSPEC) return true;
	std::size_t offset{NLMSG_LENGTH(NLMSG_ALIGN(sizeof link))};
	rtattr attribute{};
	while (copy_at(message, offset, attribute) && attribute.rta_len >= sizeof attribute) {
		if (attribute.rta_type == IFLA_WIRELESS) return true;
		offset += RTA_ALIGN(attribute.rta_len);
	}
	return false;
}

bool interesting(std::span<const char> data) {
	std::size_t offset{0};
	nlmsghdr header{};
	while (copy_at(data, offset, header) && header.nlmsg_len >= sizeof header && header.nlmsg_len <= data.size() - offset) {
		const bool link{header.nlmsg_type == RTM_NEWLINK || header.nlmsg_type == RTM_DELLINK};
		if (header.nlmsg_type == RTM_NEWADDR || header.nlmsg_type == RTM_DELADDR) return true;
		if (link && !noise(data.subspan(offset, header.nlmsg_len))) return true;
		offset += NLMSG_ALIGN(header.nlmsg_len);
		if (offset > data.size()) break;
	}
	return false;
}

}  // namespace

std::vector<Jack> read_jacks() {
	std::vector<Jack> jacks;
	for (const auto name : kJacks) {
		const std::string path{"/sys/class/net/" + std::string{name} + "/"};
		if (::access(path.c_str(), F_OK) != 0) continue;  // not on this model
		Jack jack;
		jack.name = name;
		jack.carrier = read_number(path + "carrier") == 1;
		jack.changes = read_number(path + "carrier_changes");
		const std::uint64_t state{read_number(path + "brport/state")};
		jack.settling = state == 1 || state == 2;  // listening, learning
		jacks.push_back(std::move(jack));
	}
	return jacks;
}

unsigned plain_vlan(const std::string& name) {
	const std::string path{"/sys/class/net/" + name + "/brport/bridge/bridge/"};
	return read_number(path + "vlan_filtering") == 1 ? static_cast<unsigned>(read_number(path + "default_pvid")) : 0;
}

OwnAddresses read_own_addresses(bool with_lan) {
	OwnAddresses own;
	ifaddrs* list{nullptr};
	if (::getifaddrs(&list) != 0) return own;
	for (const ifaddrs* entry{list}; entry != nullptr; entry = entry->ifa_next) {
		if (entry->ifa_addr == nullptr) continue;
		if (entry->ifa_addr->sa_family == AF_PACKET) {
			sockaddr_ll link{};
			std::memcpy(&link, entry->ifa_addr, sizeof link);
			Mac mac{};
			std::memcpy(mac.data(), link.sll_addr, mac.size());
			if (link.sll_halen == mac.size() && mac != Mac{}) own.macs.push_back(mac);
		}
		const Ipv4 address{to_ipv4(entry->ifa_addr)};
		if (address == 0) continue;
		own.addresses.push_back(address);
		if (with_lan && kLanBridge == entry->ifa_name) own.lan.push_back({address, to_ipv4(entry->ifa_netmask)});
	}
	::freeifaddrs(list);
	return own;
}

UniqueFd open_link_monitor() {
	UniqueFd fd{::socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE)};
	if (!fd) return fd;
	sockaddr_nl address{};
	address.nl_family = AF_NETLINK;
	address.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR;
	if (::bind(fd.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) fd.reset();
	return fd;
}

bool drain_link_monitor(int fd) {
	bool changed{false};
	std::array<char, 16384> buffer;
	for (int i{0}; i < kMaxMessages; ++i) {
		sockaddr_nl sender{};
		socklen_t length{sizeof sender};
		const ssize_t size{::recvfrom(fd, buffer.data(), buffer.size(), 0, reinterpret_cast<sockaddr*>(&sender), &length)};
		if (size < 0) {
			if (errno == EINTR) continue;
			if (errno != ENOBUFS) break;
			changed = true;  // some were lost
			continue;
		}
		if (sender.nl_pid != 0) continue;  // not from the kernel
		changed = changed || interesting(std::span{buffer}.first(static_cast<std::size_t>(size)));
	}
	return changed;
}

}  // namespace wandetect

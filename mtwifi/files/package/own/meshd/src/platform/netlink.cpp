#include "platform/netlink.hpp"

#include <linux/if_link.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <span>

namespace mesh::platform {
namespace {

constexpr int kMaxMessages{64};

template <typename T>
bool copy_at(std::span<const char> data, std::size_t offset, T& out) {
	if (offset > data.size() || data.size() - offset < sizeof(T)) return false;
	std::memcpy(&out, data.data() + offset, sizeof(T));
	return true;
}

// The Wi-Fi driver sends its events as link messages, up to one per probe
// request. They do not change anything here.
bool only_wireless_event(std::span<const char> message) {
	std::size_t offset{NLMSG_LENGTH(NLMSG_ALIGN(sizeof(ifinfomsg)))};
	rtattr attribute{};
	while (copy_at(message, offset, attribute) && attribute.rta_len >= sizeof attribute) {
		if (attribute.rta_type == IFLA_WIRELESS) return true;
		offset += RTA_ALIGN(attribute.rta_len);
	}
	return false;
}

bool link_changed(std::span<const char> data) {
	std::size_t offset{0};
	nlmsghdr header{};
	while (copy_at(data, offset, header) && header.nlmsg_len >= sizeof header && header.nlmsg_len <= data.size() - offset) {
		const auto message = data.subspan(offset, header.nlmsg_len);
		if (header.nlmsg_type == RTM_DELLINK || (header.nlmsg_type == RTM_NEWLINK && !only_wireless_event(message))) return true;
		offset += NLMSG_ALIGN(header.nlmsg_len);
		if (offset > data.size()) break;
	}
	return false;
}

}  // namespace

UniqueFd open_link_monitor() {
	UniqueFd fd{::socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE)};
	if (!fd) return fd;
	const int buffer{256 * 1024};
	::setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &buffer, sizeof buffer);
	sockaddr_nl address{};
	address.nl_family = AF_NETLINK;
	address.nl_groups = RTMGRP_LINK;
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
		changed = changed || link_changed(std::span{buffer}.first(static_cast<std::size_t>(size)));
	}
	return changed;
}

bool leave_bridge(const std::string& interface) {
	const unsigned index{::if_nametoindex(interface.c_str())};
	UniqueFd fd{::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE)};
	if (index == 0 || !fd) return false;
	const timeval timeout{1, 0};
	::setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);

	struct {
		nlmsghdr header;
		ifinfomsg link;
		rtattr attribute;
		std::uint32_t master;
	} request{};
	static_assert(sizeof request == NLMSG_LENGTH(sizeof(ifinfomsg)) + RTA_LENGTH(sizeof(std::uint32_t)));
	request.header.nlmsg_len = sizeof request;
	request.header.nlmsg_type = RTM_NEWLINK;
	request.header.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
	request.header.nlmsg_seq = 1;
	request.link.ifi_family = AF_UNSPEC;
	request.link.ifi_index = static_cast<int>(index);
	request.attribute.rta_type = IFLA_MASTER;
	request.attribute.rta_len = RTA_LENGTH(sizeof(std::uint32_t));
	sockaddr_nl kernel{};
	kernel.nl_family = AF_NETLINK;
	if (::sendto(fd.get(), &request, sizeof request, 0, reinterpret_cast<const sockaddr*>(&kernel), sizeof kernel) < 0) return false;

	std::array<char, 1024> answer{};
	const ssize_t size{::recv(fd.get(), answer.data(), answer.size(), 0)};
	nlmsghdr header{};
	nlmsgerr error{};
	const auto data = std::span{answer}.first(size < 0 ? 0U : static_cast<std::size_t>(size));
	return copy_at(data, 0, header) && header.nlmsg_type == NLMSG_ERROR && copy_at(data, NLMSG_HDRLEN, error) && error.error == 0;
}

}  // namespace mesh::platform

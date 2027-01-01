#include "prober.hpp"

#include <arpa/inet.h>
#include <linux/filter.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/socket.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>

#include "links.hpp"

namespace wandetect {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// dnsmasq pings a new address for three seconds before it offers it.
// Give even the 3rd retry (1200ms) >3.5s to receive a delayed OFFER.
constexpr auto kListen = 4800ms;
constexpr std::array kSendAt{0ms, 500ms, 1200ms};
constexpr int kMaxFramesPerWake{64};

// DHCP in unfragmented IPv4, and PPPoE discovery. A busy port would otherwise
// copy every frame to this program.
constexpr std::array<sock_filter, 13> kFilter{{
    {BPF_LD | BPF_H | BPF_ABS, 0, 0, 12},
    {BPF_JMP | BPF_JEQ | BPF_K, 9, 0, ETH_P_PPP_DISC},
    {BPF_JMP | BPF_JEQ | BPF_K, 0, 9, ETH_P_IP},
    {BPF_LD | BPF_B | BPF_ABS, 0, 0, 23},
    {BPF_JMP | BPF_JEQ | BPF_K, 0, 7, 17},
    {BPF_LD | BPF_H | BPF_ABS, 0, 0, 20},
    {BPF_JMP | BPF_JSET | BPF_K, 5, 0, 0x3FFF},
    {BPF_LDX | BPF_B | BPF_MSH, 0, 0, 14},
    {BPF_LD | BPF_H | BPF_IND, 0, 0, 16},
    {BPF_JMP | BPF_JEQ | BPF_K, 1, 0, 67},
    {BPF_JMP | BPF_JEQ | BPF_K, 0, 1, 68},
    {BPF_RET | BPF_K, 0, 0, 2048},
    {BPF_RET | BPF_K, 0, 0, 0},
}};

struct Port {
	UniqueFd fd;
	int index{0};
	unsigned plain_vlan{0};
	Question question;
};

Port open_port(const std::string& name) {
	Port port;
	// Protocol 0: nothing arrives before the filter is in place.
	UniqueFd fd{::socket(AF_PACKET, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)};
	ifreq request{};
	if (!fd || name.size() >= sizeof request.ifr_name) return port;
	std::memcpy(request.ifr_name, name.data(), name.size());
	if (::ioctl(fd.get(), SIOCGIFHWADDR, &request) != 0) return port;
	std::memcpy(port.question.mac.data(), request.ifr_hwaddr.sa_data, port.question.mac.size());
	port.index = static_cast<int>(::if_nametoindex(name.c_str()));
	port.plain_vlan = plain_vlan(name);

	std::array<sock_filter, kFilter.size()> code{kFilter};
	const sock_fprog program{static_cast<unsigned short>(code.size()), code.data()};
	const int on{1};
	if (::setsockopt(fd.get(), SOL_SOCKET, SO_ATTACH_FILTER, &program, sizeof program) != 0 ||
	    ::setsockopt(fd.get(), SOL_PACKET, PACKET_AUXDATA, &on, sizeof on) != 0)
		return port;
	sockaddr_ll address{};
	address.sll_family = AF_PACKET;
	// All protocols: the bridge takes the frames of its ports away before a socket
	// for a single protocol would get them.
	address.sll_protocol = htons(ETH_P_ALL);
	address.sll_ifindex = port.index;
	if (port.index == 0 || ::bind(fd.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) return port;
	port.fd = std::move(fd);
	return port;
}

void send_frame(const Port& port, std::span<const std::uint8_t> frame) {
	sockaddr_ll address{};
	address.sll_family = AF_PACKET;
	address.sll_ifindex = port.index;
	address.sll_halen = ETH_ALEN;
	std::fill_n(address.sll_addr, ETH_ALEN, std::uint8_t{0xFF});
	// It is sent three times, so one failure does not matter.
	(void)::sendto(port.fd.get(), frame.data(), frame.size(), 0, reinterpret_cast<const sockaddr*>(&address), sizeof address);
}

// Frames of a VLAN are not for a WAN without one; the kernel has taken the tag out of the data.
bool tagged(msghdr& message, unsigned plain) {
	const cmsghdr* const part{CMSG_FIRSTHDR(&message)};  // the only one that was asked for
	if (part == nullptr || part->cmsg_level != SOL_PACKET || part->cmsg_type != PACKET_AUXDATA || part->cmsg_len < CMSG_LEN(sizeof(tpacket_auxdata)))
		return false;
	tpacket_auxdata data{};
	std::memcpy(&data, CMSG_DATA(part), sizeof data);
	const unsigned id{data.tp_vlan_tci & 0x0FFFU};
	return (data.tp_status & TP_STATUS_VLAN_VALID) != 0 && id != 0 && id != plain;
}

void receive(const Port& port, std::size_t number, Survey& survey) {
	std::array<std::uint8_t, 2048> buffer;
	for (int i{0}; i < kMaxFramesPerWake; ++i) {
		alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(tpacket_auxdata))> control{};
		sockaddr_ll sender{};
		iovec data{buffer.data(), buffer.size()};
		msghdr message{};
		message.msg_name = &sender;
		message.msg_namelen = sizeof sender;
		message.msg_iov = &data;
		message.msg_iovlen = 1;
		message.msg_control = control.data();
		message.msg_controllen = control.size();
		const ssize_t size{::recvmsg(port.fd.get(), &message, 0)};
		if (size < 0) {
			if (errno == EINTR) continue;
			return;
		}
		// The tap also shows what goes out, such as the answers of our own dnsmasq.
		if (sender.sll_pkttype == PACKET_OUTGOING || (message.msg_flags & MSG_TRUNC) != 0 || tagged(message, port.plain_vlan)) continue;
		survey.receive(number, std::span{buffer}.first(static_cast<std::size_t>(size)));
	}
}

}  // namespace

std::vector<PortResult> probe_jacks(bool with_lan) {
	Survey survey{read_own_addresses(with_lan)};
	std::vector<Port> ports;
	std::uint32_t base{0};
	if (::getrandom(&base, sizeof base, GRND_NONBLOCK) != static_cast<ssize_t>(sizeof base))
		base = static_cast<std::uint32_t>(Clock::now().time_since_epoch().count());
	bool any{false};
	for (const auto& jack : read_jacks()) {
		Port port;
		if (jack.carrier) port = open_port(jack.name);
		port.question.id = base + static_cast<std::uint32_t>(ports.size());
		survey.add_port(jack.name, jack.carrier, port.question);
		any = any || port.fd;
		ports.push_back(std::move(port));
	}
	if (!any) return survey.results();

	const auto start = Clock::now();
	std::size_t sent{0};
	for (;;) {
		const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
		if (age >= kListen) break;
		if (sent < kSendAt.size() && age >= kSendAt[sent]) {
			for (const auto& port : ports) {
				if (!port.fd) continue;
				send_frame(port, build_discover(port.question));
				send_frame(port, build_padi(port.question));
			}
			++sent;
			continue;
		}
		const auto next = sent < kSendAt.size() ? kSendAt[sent] : kListen;
		std::vector<pollfd> wait;
		for (const auto& port : ports) wait.push_back({port.fd.get(), POLLIN, 0});  // poll() skips -1
		if (::poll(wait.data(), wait.size(), static_cast<int>((next - age).count()) + 1) <= 0) continue;
		for (std::size_t i{0}; i < ports.size(); ++i) {
			if (wait[i].revents != 0) receive(ports[i], i, survey);
		}
	}
	return survey.results();
}

}  // namespace wandetect

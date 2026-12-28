#include <arpa/inet.h>
#include <linux/filter.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <sys/socket.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>

#include "mesh/mtwifi.hpp"
#include "mesh/platform.hpp"
#include "platform/netlink.hpp"
#include "platform/system.hpp"

namespace mesh::platform {
namespace {

// From linux/if_ether.h, which does not go together with every libc header.
constexpr std::uint16_t kAllProtocols{0x0003};
constexpr int kMaxFramesPerRound{64};
constexpr std::chrono::seconds kRefreshInterval{5};

// Passes untagged 1905 and LLDP frames. A VLAN tag means another network, such
// as the guest network.
bool attach_filter(int fd) {
	std::array<sock_filter, 7> code{{
	    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, static_cast<std::uint32_t>(SKF_AD_OFF + SKF_AD_VLAN_TAG_PRESENT)),
	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 4),
	    BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 12),
	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, kEtherType1905, 1, 0),
	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, kEtherTypeLldp, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, 0xFFFF),
	    BPF_STMT(BPF_RET | BPF_K, 0),
	}};
	const sock_fprog program{static_cast<unsigned short>(code.size()), code.data()};
	return ::setsockopt(fd, SOL_SOCKET, SO_ATTACH_FILTER, &program, sizeof program) == 0;
}

bool join(int fd, int index, unsigned short type, const MacAddr& address) {
	packet_mreq request{};
	request.mr_ifindex = index;
	request.mr_type = type;
	request.mr_alen = 6;
	std::memcpy(request.mr_address, address.octets.data(), address.octets.size());
	return ::setsockopt(fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &request, sizeof request) == 0;
}

UniqueFd open_port(int index, const MacAddr& al_mac) {
	// Protocol 0 receives nothing until the filter is in place. It has to be "all
	// protocols" then: the bridge takes frames away before sockets for a single
	// protocol get to see them.
	UniqueFd fd{::socket(AF_PACKET, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)};
	if (!fd || !attach_filter(fd.get())) return {};
	const int on{1};
	::setsockopt(fd.get(), SOL_PACKET, PACKET_IGNORE_OUTGOING, &on, sizeof on);
	sockaddr_ll address{};
	address.sll_family = AF_PACKET;
	address.sll_protocol = htons(kAllProtocols);
	address.sll_ifindex = index;
	if (::bind(fd.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) return {};
	if (!join(fd.get(), index, PACKET_MR_MULTICAST, kMulticast1905) || !join(fd.get(), index, PACKET_MR_MULTICAST, kMulticastLldp)) return {};
	// The AL MAC belongs to no interface. A bridge port is usually promiscuous, but
	// not when it is the only one, so ask for the address as well.
	if (!join(fd.get(), index, PACKET_MR_UNICAST, al_mac) && !join(fd.get(), index, PACKET_MR_PROMISC, {})) return {};
	return fd;
}

}  // namespace

BridgeTransport::BridgeTransport(EventLoop& loop, Options options)
    : loop_{loop}, options_{std::move(options)}, links_{open_link_monitor()}, bridge_socket_{::socket(AF_PACKET, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)} {
	if (!links_ || !bridge_socket_) log(LogLevel::error, "無法開啟網路介面的 socket");
	loop_.add(links_.get(), EPOLLIN, [this](std::uint32_t) { changed_ = drain_link_monitor(links_.get()) || changed_; });
}

BridgeTransport::~BridgeTransport() {
	loop_.remove(links_.get());
	for (const auto& [name, socket] : sockets_) loop_.remove(socket.fd.get());
}

void BridgeTransport::refresh(Time now) {
	changed_ = false;
	next_refresh_ = now + kRefreshInterval;
	auto members = bridge_members(options_.bridge);
	const auto separate = read_file(kSeparatePorts, 4096).value_or(std::string{});
	std::set<MacAddr> others;
	std::erase_if(members, [&](const InterfaceFacts& member) {
		if (!separate_port(separate, member.name)) return false;
		if (!member.mac.is_zero()) others.insert(member.mac);
		return true;
	});
	bridge_index_ = static_cast<int>(::if_nametoindex(options_.bridge.c_str()));

	std::map<std::string, int> open;
	for (const auto& [name, socket] : sockets_) open.emplace(name, socket.index);
	const auto changes = plan_sockets(open, members);
	for (const auto& name : changes.close) close_socket(name);
	for (const auto& interface : changes.open) open_socket(interface);

	own_ = std::move(others);
	own_.insert(options_.al_mac);
	if (const auto mac = interface_mac(options_.bridge); !mac.is_zero()) own_.insert(mac);
	for (const auto& member : members) {
		if (!member.mac.is_zero()) own_.insert(member.mac);
		if (const auto socket = sockets_.find(member.name); socket != sockets_.end()) socket->second.mac = member.mac;
	}
	new_cable_ = new_cable(members_, members) || new_cable_;
	members_ = std::move(members);
	// A port without a socket cannot take part.
	auto usable = members_;
	std::erase_if(usable, [this](const InterfaceFacts& member) { return !sockets_.contains(member.name); });
	ports_ = make_ports(usable, details_ ? details_() : std::map<std::string, WirelessDetails>{});
}

void BridgeTransport::tick(Time now) {
	if (changed_ || now >= next_refresh_) refresh(now);
}

void BridgeTransport::open_socket(const InterfaceFacts& interface) {
	UniqueFd fd{open_port(interface.index, options_.al_mac)};
	const std::string name{interface.name};
	if (!fd || !loop_.add(fd.get(), EPOLLIN, [this, name](std::uint32_t) { receive(name); })) {
		log(LogLevel::warning, "無法在 " + name + " 收送 1905 訊息");
		return;
	}
	sockets_.insert_or_assign(name, Socket{std::move(fd), interface.index, interface.mac});
}

void BridgeTransport::close_socket(const std::string& name) {
	const auto it = sockets_.find(name);
	if (it == sockets_.end()) return;
	loop_.remove(it->second.fd.get());
	sockets_.erase(it);
}

void BridgeTransport::receive(const std::string& name) {
	const auto socket = sockets_.find(name);
	if (socket == sockets_.end()) return;
	const int fd{socket->second.fd.get()};
	// Handled only after reading, because a handler may close this socket.
	std::vector<Frame> frames;
	std::array<std::uint8_t, 2048> buffer;
	for (int i{0}; i < kMaxFramesPerRound; ++i) {
		sockaddr_ll sender{};
		socklen_t length{sizeof sender};
		const ssize_t size{::recvfrom(fd, buffer.data(), buffer.size(), MSG_TRUNC, reinterpret_cast<sockaddr*>(&sender), &length)};
		if (size < 0) {
			// ENETDOWN is reported once when the interface goes down.
			if (errno == EINTR || errno == ENETDOWN) continue;
			break;
		}
		if (sender.sll_pkttype == PACKET_OUTGOING || static_cast<std::size_t>(size) > buffer.size()) continue;
		if (auto frame = decode_frame(name, ByteView{buffer}.first(static_cast<std::size_t>(size)), own_)) frames.push_back(std::move(*frame));
	}
	if (!handler_) return;
	const auto now = Clock::now();
	for (const auto& frame : frames) handler_(frame, now);
}

bool BridgeTransport::send(const std::string& port, const MacAddr& destination, std::uint16_t ether_type, ByteView payload) {
	int fd{bridge_socket_.get()};
	int index{bridge_index_};
	MacAddr source{options_.al_mac};
	if (!port.empty()) {
		const auto socket = sockets_.find(port);
		if (socket == sockets_.end()) return false;
		fd = socket->second.fd.get();
		index = socket->second.index;
		source = socket->second.mac;
	} else if (destination.is_multicast()) {
		return false;  // would go out of every port
	}
	const Bytes frame{encode_frame(destination, source, ether_type, payload)};
	if (frame.empty() || fd < 0 || index <= 0) return false;
	sockaddr_ll address{};
	address.sll_family = AF_PACKET;
	address.sll_protocol = htons(ether_type);
	address.sll_ifindex = index;
	address.sll_halen = 6;
	std::memcpy(address.sll_addr, destination.octets.data(), destination.octets.size());
	return ::sendto(fd, frame.data(), frame.size(), MSG_NOSIGNAL, reinterpret_cast<const sockaddr*>(&address), sizeof address) ==
	       static_cast<ssize_t>(frame.size());
}

}  // namespace mesh::platform

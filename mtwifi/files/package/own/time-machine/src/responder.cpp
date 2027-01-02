#include "responder.hpp"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace timemachine {
namespace {

constexpr std::uint16_t kPort{5353};

int fail(const char* what) {
	std::fprintf(stderr, "time-machine: %s: %s\n", what, std::strerror(errno));
	return 1;
}

sockaddr_in group() {
	sockaddr_in to{};
	to.sin_family = AF_INET;
	to.sin_port = htons(kPort);
	to.sin_addr.s_addr = htonl(0xE00000FBU);  // 224.0.0.251
	return to;
}

std::vector<Ipv4> addresses_of(const std::string& device) {
	std::vector<Ipv4> result;
	ifaddrs* all{nullptr};
	if (getifaddrs(&all) != 0) return result;
	for (const ifaddrs* a{all}; a != nullptr; a = a->ifa_next) {
		if (a->ifa_addr == nullptr || a->ifa_addr->sa_family != AF_INET || device != a->ifa_name) continue;
		sockaddr_in in{};
		std::memcpy(&in, a->ifa_addr, sizeof in);
		Ipv4 address{};
		std::memcpy(address.data(), &in.sin_addr, address.size());
		result.push_back(address);
	}
	freeifaddrs(all);
	return result;
}

std::int64_t now() {
	timespec t{};
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

class Responder {
public:
	Responder(int fd, std::string device, Service service) : fd_{fd}, device_{std::move(device)}, service_{std::move(service)} {}

	// The address comes from the main router and can change.
	void refresh() {
		auto found = addresses_of(device_);
		if (found == addresses_) return;
		addresses_ = std::move(found);
		records_ = records_of(service_, addresses_);
		announcements_ = 3;
	}

	void announce_if_new() {
		if (announcements_ == 0 || addresses_.empty()) return;
		--announcements_;
		send(build_answer(records_), group());
	}

	void answer() {
		std::uint8_t packet[9000];
		sockaddr_in from{};
		socklen_t size{sizeof from};
		const auto n = recvfrom(fd_, packet, sizeof packet, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&from), &size);
		if (n <= 0 || addresses_.empty()) return;
		const auto query = parse_query({packet, static_cast<std::size_t>(n)});
		if (!query) return;
		const bool legacy{ntohs(from.sin_port) != kPort};
		std::vector<Record> answers;
		const Question* asked{nullptr};
		bool unicast{!query->questions.empty()};
		for (const auto& question : query->questions) {
			bool mine{false};
			for (const auto& record : records_) {
				if (!matches(question, record)) continue;
				mine = true;
				answers.push_back(record);
			}
			if (mine && asked == nullptr) asked = &question;
			unicast = unicast && question.unicast;
		}
		if (answers.empty()) return;
		if (legacy) return send(build_answer(answers, query->id, asked), from);
		send(build_answer(answers), unicast ? from : group());
	}

	// Takes the service off the screens at once.
	void goodbye() {
		auto records = records_;
		for (auto& record : records) record.ttl = 0;
		if (!addresses_.empty()) send(build_answer(records), group());
	}

	[[nodiscard]] bool busy() const { return announcements_ > 0; }

private:
	void send(const Bytes& packet, const sockaddr_in& to) const {
		if (sendto(fd_, packet.data(), packet.size(), MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&to), sizeof to) < 0) fail("send");
	}

	int fd_;
	std::string device_;
	Service service_;
	std::vector<Ipv4> addresses_;
	std::vector<Record> records_;
	int announcements_{0};
};

}  // namespace

int announce(const std::string& device, const Service& service) {
	sigset_t signals;
	sigemptyset(&signals);
	sigaddset(&signals, SIGTERM);
	sigaddset(&signals, SIGINT);
	sigprocmask(SIG_BLOCK, &signals, nullptr);
	const int stop{signalfd(-1, &signals, SFD_CLOEXEC)};
	const int fd{socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)};
	if (stop < 0 || fd < 0) return fail("socket");
	const int yes{1};
	const unsigned char hops{255};
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
	setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof yes);
	setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &hops, sizeof hops);
	if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, device.c_str(), static_cast<socklen_t>(device.size() + 1)) != 0) return fail(device.c_str());
	sockaddr_in local{};
	local.sin_family = AF_INET;
	local.sin_port = htons(kPort);
	if (bind(fd, reinterpret_cast<const sockaddr*>(&local), sizeof local) != 0) return fail("bind");
	ip_mreqn member{};
	member.imr_multiaddr = group().sin_addr;
	member.imr_ifindex = static_cast<int>(if_nametoindex(device.c_str()));
	if (setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &member, sizeof member) != 0 || setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &member, sizeof member) != 0) {
		return fail("multicast");
	}

	Responder responder{fd, device, service};
	std::int64_t checked{-100};
	std::int64_t announced{-100};
	pollfd wait[2]{{fd, POLLIN, 0}, {stop, POLLIN, 0}};
	while (true) {
		if (now() - checked >= 15) {
			responder.refresh();
			checked = now();
		}
		if (now() - announced >= 1) {
			responder.announce_if_new();
			announced = now();
		}
		if (poll(wait, 2, responder.busy() ? 1000 : 15'000) < 0 && errno != EINTR) return fail("poll");
		if (wait[1].revents != 0) break;
		if (wait[0].revents != 0) responder.answer();
	}
	responder.goodbye();
	return 0;
}

}  // namespace timemachine

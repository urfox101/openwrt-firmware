#include "tracker.hpp"

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <span>

#include "bencode.hpp"
#include "torrent.hpp"
#include "wire.hpp"

namespace downloads {
namespace {

using wire::get32;

constexpr std::size_t kAnswer{1024 * 1024};

void put(std::string& out, std::uint64_t value, unsigned bytes) {
	for (unsigned i{bytes}; i-- > 0;) out += static_cast<char>(value >> (8 * i) & 255U);
}

std::string_view view(std::span<const std::uint8_t> data) { return {reinterpret_cast<const char*>(data.data()), data.size()}; }

// The answer goes out in the form that trackers use over HTTP.
[[noreturn]] void ask_http(const std::string& url, const Announce& a) {
	constexpr std::array names{"", "completed", "started", "stopped"};
	std::string full{url + (url.contains('?') ? "&" : "?")};
	full += "info_hash=" + percent_encode(a.hash) + "&peer_id=" + percent_encode(a.id) + "&port=6881&uploaded=" + std::to_string(a.sent) +
	        "&downloaded=" + std::to_string(a.received) + "&left=" + std::to_string(a.left) + "&compact=1&numwant=80";
	if (a.event != Announce::Event::none) full += std::string{"&event="} + names[static_cast<std::size_t>(a.event)];
	execlp("curl", "curl", "-q", "-g", "-s", "-f", "-L", "--max-redirs", "3", "--proto", "=http,https", "-m", "30", "--max-filesize", "1000000", "-A", "downloads/0.1",
	       "--url", full.c_str(), nullptr);
	_exit(127);
}

std::string exchange(int fd, const std::string& packet, std::uint32_t action, std::uint32_t transaction) {
	for (int tries{0}; tries < 3; ++tries) {
		if (send(fd, packet.data(), packet.size(), 0) < 0) return {};
		const auto end = now_ms() + 5000;
		while (now_ms() < end) {
			pollfd p{fd, POLLIN, 0};
			if (poll(&p, 1, static_cast<int>(std::max<std::int64_t>(0, end - now_ms()))) <= 0) break;
			char part[4096];
			const auto n = recv(fd, part, sizeof part, 0);
			if (n < 0) return {};
			const std::string text{part, static_cast<std::size_t>(n)};
			if (text.size() >= 8 && get32(text, 4) == transaction) return get32(text, 0) == action ? text : std::string{};
		}
	}
	return {};
}

[[noreturn]] void ask_udp(const std::string& url, const Announce& a) {
	const std::string place{url.substr(6, url.find('/', 6) - 6)};
	const auto colon = place.rfind(':');
	if (colon == std::string::npos) _exit(1);
	addrinfo hints{};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	addrinfo* found{nullptr};
	if (getaddrinfo(place.substr(0, colon).c_str(), place.substr(colon + 1).c_str(), &hints, &found) != 0 || found == nullptr) _exit(1);
	const int fd{socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)};
	if (fd < 0 || connect(fd, found->ai_addr, found->ai_addrlen) != 0) _exit(1);
	std::array<std::uint32_t, 3> random{};
	if (getrandom(random.data(), sizeof random, 0) != static_cast<ssize_t>(sizeof random)) _exit(1);

	std::string packet;
	put(packet, 0x41727101980U, 8);
	put(packet, 0, 4);
	put(packet, random[0], 4);
	const auto hello = exchange(fd, packet, 0, random[0]);
	if (hello.size() < 16) _exit(1);

	packet = hello.substr(8, 8);
	put(packet, 1, 4);
	put(packet, random[1], 4);
	packet += view(a.hash);
	packet += view(a.id);
	put(packet, a.received, 8);
	put(packet, a.left, 8);
	put(packet, a.sent, 8);
	put(packet, static_cast<std::uint32_t>(a.event), 4);
	put(packet, 0, 4);  // our address, as the tracker sees it
	put(packet, random[2], 4);
	put(packet, 80, 4);
	put(packet, 6881, 2);
	const auto answer = exchange(fd, packet, 1, random[1]);
	if (answer.size() < 20) _exit(1);
	const auto text = "d" + encode("interval") + encode(std::int64_t{get32(answer, 8)}) + encode("peers") + encode(std::string_view{answer}.substr(20)) + "e";
	_exit(write(STDOUT_FILENO, text.data(), text.size()) == static_cast<ssize_t>(text.size()) ? 0 : 1);
}

}  // namespace

bool is_public(const Address& address) {
	const auto [a, b, c, d] = address.ip;
	(void)c;
	(void)d;
	return address.port != 0 && a != 0 && a != 10 && a != 127 && a < 224 && !(a == 100 && b >= 64 && b < 128) && !(a == 169 && b == 254) && !(a == 172 && b >= 16 && b < 32) &&
	       !(a == 192 && b == 168);
}

Request::Request(const std::string& url, const Announce& announce) {
	int ends[2];
	if (pipe2(ends, O_CLOEXEC) != 0) return;
	out_.reset(ends[0]);
	const Fd in{ends[1]};
	child_ = fork();
	if (child_ != 0) {
		fcntl(out_.get(), F_SETFL, O_NONBLOCK);
		return;
	}
	signal(SIGTERM, SIG_DFL);
	dup2(in.get(), STDOUT_FILENO);
	// Otherwise connections that the parent closes would stay open here.
	syscall(SYS_close_range, 3U, ~0U, 0U);
	if (url.starts_with("udp://")) ask_udp(url, announce);
	ask_http(url, announce);
}

Request::~Request() {
	if (child_ <= 0) return;
	kill(child_, SIGKILL);
	waitpid(child_, nullptr, 0);
}

bool Request::read() {
	if (!out_) return true;
	char part[4096];
	while (true) {
		const auto n = ::read(out_.get(), part, sizeof part);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) return errno != EAGAIN;
		if (n == 0 || text_.size() > kAnswer) return true;
		text_.append(part, static_cast<std::size_t>(n));
	}
}

std::optional<Answer> Request::result() const {
	const auto value = decode(text_);
	if (!value || value->kind != Value::Kind::dictionary || !value->text_of("failure reason").empty()) return std::nullopt;
	Answer answer;
	answer.interval = static_cast<int>(std::clamp<std::int64_t>(value->number_of("interval").value_or(1800), 60, 7200));
	answer.peers = wire::compact_addresses(value->text_of("peers"));
	return answer;
}

}  // namespace downloads

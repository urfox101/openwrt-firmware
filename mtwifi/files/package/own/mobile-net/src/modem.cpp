#include "modem.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "detect.hpp"

namespace mobilenet {
namespace {

volatile sig_atomic_t stop{0};

std::int64_t now_ms() {
	timespec t{};
	clock_gettime(CLOCK_MONOTONIC, &t);
	return std::int64_t{t.tv_sec} * 1000 + t.tv_nsec / 1'000'000;
}

class Modem {
public:
	explicit Modem(const Dial& options) : options_{options} {}
	int run();

private:
	bool open_control();
	bool send(const Bytes& message);
	bool unplugged() {
		close(fd_);
		fd_ = -1;
		lost_ = true;
		return false;
	}
	std::optional<Message> receive(int timeout);
	std::optional<Message> call(Cid cid, bool set, const Bytes& body, int timeout = 30'000);
	// A problem that goes away by itself, or one that needs the user.
	bool failed(const char* error, bool permanent = false);
	bool unlock();
	bool registered();
	bool connect();
	void watch();
	void refresh();
	void tell(const char* event, const char* error, const IpSettings& ip = {}) const;
	void save(const char* state) const;
	void notice(const Message& message);

	const Dial& options_;
	int fd_{-1};
	std::uint16_t longest_{4096};
	std::uint32_t transaction_{0};
	Assembler assembler_;
	bool lost_{false};
	std::uint32_t registration_{0};
	std::string network_;
	std::uint32_t signal_{99};
	std::string error_;
};

bool Modem::open_control() {
	if (options_.control.starts_with("fd:")) {
		fd_ = std::atoi(options_.control.c_str() + 3);
	} else {
		fd_ = open(options_.control.c_str(), O_RDWR | O_CLOEXEC | O_NONBLOCK);
		std::uint16_t size{0};
		if (fd_ >= 0 && ioctl(fd_, _IOR('H', 0xA0, std::uint16_t), &size) == 0 && size >= 64) longest_ = size;
	}
	if (fd_ < 0) return failed("NO_DEVICE");
	// An earlier session can have been left open, and some modems need a moment after they were plugged in.
	for (int tries{0}; tries < 4 && stop == 0; ++tries) {
		const auto id = ++transaction_;
		if (!send(open_message(id, longest_))) return failed("NO_DEVICE");
		const auto end = now_ms() + 8000;
		while (now_ms() < end && stop == 0) {
			const auto answer = receive(static_cast<int>(end - now_ms()));
			if (answer && answer->kind == Message::Kind::opened && answer->transaction == id) {
				if (answer->status == 0) return true;
				break;
			}
			if (fd_ < 0) return failed("NO_DEVICE");
		}
	}
	return failed("MODEM_SILENT");
}

bool Modem::send(const Bytes& message) {
	// The driver wants one message with one call; ours always fit into one part.
	for (const auto end = now_ms() + 5000; now_ms() < end;) {
		const auto n = write(fd_, message.data(), message.size());
		if (n == static_cast<ssize_t>(message.size())) return true;
		if (n >= 0) return false;
		if (errno != EAGAIN && errno != EINTR) return unplugged();
		pollfd wait{fd_, POLLOUT, 0};
		poll(&wait, 1, 500);
	}
	return false;
}

std::optional<Message> Modem::receive(int timeout) {
	pollfd wait{fd_, POLLIN, 0};
	if (fd_ < 0 || poll(&wait, 1, timeout) <= 0) return std::nullopt;
	std::uint8_t packet[65536];
	const auto n = read(fd_, packet, sizeof packet);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) return std::nullopt;
	if (n <= 0) {
		unplugged();
		return std::nullopt;
	}
	auto message = assembler_.add({packet, static_cast<std::size_t>(n)});
	if (message && message->kind == Message::Kind::indication) notice(*message);
	return message;
}

std::optional<Message> Modem::call(Cid cid, bool set, const Bytes& body, int timeout) {
	const auto id = ++transaction_;
	if (fd_ < 0 || !send(command_message(id, cid, set, body))) return std::nullopt;
	const auto end = now_ms() + timeout;
	while (fd_ >= 0 && stop == 0 && now_ms() < end) {
		auto answer = receive(static_cast<int>(end - now_ms()));
		if (!answer || answer->transaction != id) continue;
		if (answer->kind == Message::Kind::error) return std::nullopt;
		if (answer->kind == Message::Kind::done && answer->basic && answer->cid == cid) return answer;
	}
	return std::nullopt;
}

void Modem::notice(const Message& message) {
	if (!message.basic) return;
	const std::span<const std::uint8_t> body{message.body};
	if (message.cid == Cid::connect && get32(body, 0) == 0 && get32(body, 4) == 3) lost_ = true;
	if (message.cid == Cid::signal) signal_ = get32(body, 0);
}

bool Modem::failed(const char* error, bool permanent) {
	if (stop != 0) return false;
	error_ = error;
	std::fprintf(stderr, "mobile-net: %s\n", error);
	save("failed");
	tell(permanent ? "blocked" : "failed", error);
	return false;
}

bool Modem::unlock() {
	// The card needs a while to start.
	for (int tries{0}; stop == 0; ++tries) {
		const auto ready = call(Cid::ready, false, {});
		if (!ready) return failed(fd_ < 0 ? "NO_DEVICE" : "MODEM_SILENT");
		const auto state = get32(ready->body, 0);
		if (state == 1) return true;
		if (state == 2) return failed("NO_SIM", true);
		if (state == 3) return failed("BAD_SIM", true);
		if (state == 6) break;
		if (tries >= 20) return failed("SIM_NOT_READY");
		sleep(1);
	}
	if (stop != 0) return false;
	const auto lock = call(Cid::pin, false, {});
	if (!lock) return failed("MODEM_SILENT");
	if (get32(lock->body, 4) == 0) return true;
	if (get32(lock->body, 0) != 2) return failed("PUK_NEEDED", true);
	if (options_.pin.empty()) return failed("PIN_NEEDED", true);
	// A wrong one is never tried twice: after the third the card is locked.
	if (get32(lock->body, 8) < 3) return failed("PIN_TRIES_LEFT", true);
	const auto entered = call(Cid::pin, true, enter_pin(options_.pin));
	if (!entered) return failed("MODEM_SILENT");
	if (entered->status != 0) return failed("PIN_WRONG", true);
	return true;
}

bool Modem::registered() {
	for (int tries{0}; tries < 60 && stop == 0; ++tries) {
		const auto answer = call(Cid::registration, false, {});
		if (!answer) return failed(fd_ < 0 ? "NO_DEVICE" : "MODEM_SILENT");
		registration_ = get32(answer->body, 4);
		network_ = text_at(answer->body, 28);
		if (registration_ == 3 || registration_ == 5) return true;
		if (registration_ == 4) return options_.roaming || failed("ROAMING", true);
		save("searching");
		sleep(2);
	}
	return failed(registration_ == 6 ? "NETWORK_DENIED" : "NO_NETWORK");
}

bool Modem::connect() {
	const auto packet = call(Cid::packet, true, attach(), 60'000);
	// Some say that it is done already, which shows in the next step anyway.
	if (!packet) return failed(fd_ < 0 ? "NO_DEVICE" : "MODEM_SILENT");
	const auto answer = call(Cid::connect, true, connect_body(true, options_.access), 120'000);
	if (!answer) return failed(fd_ < 0 ? "NO_DEVICE" : "MODEM_SILENT");
	const auto state = get32(answer->body, 4);
	if (answer->status != 0 || (state != 1 && state != 2)) {
		std::fprintf(stderr, "mobile-net: status %u, reason of the network %u\n", answer->status, get32(answer->body, 32));
		return failed("CONNECT_REFUSED");
	}
	const auto settings = call(Cid::ip, false, ip_query());
	if (!settings || settings->status != 0) return failed("NO_ADDRESS");
	if (lost_) return failed("CONNECT_REFUSED");
	refresh();
	save("connected");
	tell("up", "", parse_ip(settings->body));
	return true;
}

void Modem::refresh() {
	if (const auto answer = call(Cid::signal, false, {})) signal_ = get32(answer->body, 0);
	if (const auto answer = call(Cid::registration, false, {})) {
		registration_ = get32(answer->body, 4);
		network_ = text_at(answer->body, 28);
	}
}

void Modem::watch() {
	auto next = now_ms() + 30'000;
	while (stop == 0 && !lost_) {
		(void)receive(static_cast<int>(std::max<std::int64_t>(0, next - now_ms())));
		if (now_ms() < next || lost_) continue;
		next = now_ms() + 30'000;
		refresh();
		save("connected");
		// Not every modem says when the connection is gone.
		auto body = connect_body(false, {});
		const auto state = call(Cid::connect, false, body);
		if (state && state->status == 0 && get32(state->body, 4) == 3) lost_ = true;
	}
}

void Modem::tell(const char* event, const char* error, const IpSettings& ip) const {
	std::string dns;
	for (const auto& server : ip.dns) dns += (dns.empty() ? "" : " ") + server;
	const pid_t child{fork()};
	if (child == 0) {
		setenv("EVENT", event, 1);
		setenv("ERROR", error, 1);
		setenv("DEVICE", options_.device.c_str(), 1);
		setenv("ADDRESS", ip.address.c_str(), 1);
		setenv("PREFIX", std::to_string(ip.prefix).c_str(), 1);
		setenv("GATEWAY", ip.gateway.c_str(), 1);
		setenv("DNS", dns.c_str(), 1);
		setenv("MTU", ip.mtu != 0 ? std::to_string(ip.mtu).c_str() : "", 1);
		unsetenv("MOBILE_PIN");
		unsetenv("MOBILE_PASSWORD");
		signal(SIGTERM, SIG_DFL);
		execl(options_.script.c_str(), options_.script.c_str(), nullptr);
		_exit(127);
	}
	while (child > 0 && waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
	}
}

void Modem::save(const char* state) const {
	const std::string fresh{options_.status + ".new"};
	std::FILE* f{std::fopen(fresh.c_str(), "we")};
	if (f == nullptr) return;
	// 0 to 31, as steps of 2 dBm from -113
	const std::string dbm{signal_ <= 31 ? std::to_string(static_cast<int>(signal_) * 2 - 113) : "null"};
	std::fprintf(f, "{\"state\":\"%s\",\"error\":\"%s\",\"network\":%s,\"roaming\":%s,\"signal\":%s}\n", state, error_.c_str(), json_text(network_).c_str(),
	             registration_ == 4 ? "true" : "false", dbm.c_str());
	std::fclose(f);
	(void)std::rename(fresh.c_str(), options_.status.c_str());
}

int Modem::run() {
	struct sigaction action {};
	action.sa_handler = [](int) { stop = 1; };
	sigaction(SIGTERM, &action, nullptr);
	sigaction(SIGINT, &action, nullptr);
	signal(SIGPIPE, SIG_IGN);

	save("starting");
	const bool opened{open_control()};
	bool connected{false};
	if (opened && unlock()) {
		// Some are in flight mode until somebody asks.
		if (const auto radio = call(Cid::radio, false, {}); radio && get32(radio->body, 4) == 0) (void)call(Cid::radio, true, radio_on());
		connected = registered() && connect();
	}
	if (connected) watch();
	const bool asked{stop != 0};
	stop = 0;
	if (opened && fd_ >= 0) {
		if (connected && !lost_) (void)call(Cid::connect, true, connect_body(false, {}), 5000);
		if (fd_ >= 0 && send(close_message(++transaction_))) (void)receive(2000);
	}
	if (fd_ >= 0) close(fd_);
	if (asked) {
		unlink(options_.status.c_str());
		return 0;
	}
	if (connected) {
		error_ = "LOST";
		save("failed");
		std::fprintf(stderr, "mobile-net: the connection is gone\n");
	} else {
		// netifd starts us again at once.
		for (int i{0}; i < 10 && options_.control.starts_with("/") && stop == 0; ++i) sleep(1);
	}
	return 1;
}

}  // namespace

int dial(const Dial& options) { return Modem{options}.run(); }

}  // namespace mobilenet

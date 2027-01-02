#include "session.hpp"

#include <arpa/inet.h>
#include <crypt.h>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

#include "text.hpp"

namespace ftpshare {
namespace {

constexpr int kIdle{300'000};    // milliseconds without a command
constexpr int kStalled{60'000};  // the same without any data

class Fd {
public:
	Fd() = default;
	explicit Fd(int fd) : fd_{fd} {}
	Fd(const Fd&) = delete;
	Fd& operator=(const Fd&) = delete;
	~Fd() { reset(); }
	void reset(int fd = -1) {
		if (fd_ >= 0) close(fd_);
		fd_ = fd;
	}
	[[nodiscard]] int get() const { return fd_; }
	[[nodiscard]] explicit operator bool() const { return fd_ >= 0; }

private:
	int fd_{-1};
};

bool wait_for(int fd, short events, int timeout) {
	pollfd p{fd, events, 0};
	int n{};
	do {
		n = poll(&p, 1, timeout);
	} while (n < 0 && errno == EINTR);
	return n > 0;
}

bool send_all(int fd, const char* data, std::size_t size) {
	while (size > 0) {
		if (!wait_for(fd, POLLOUT, kStalled)) return false;
		const auto n = send(fd, data, size, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
		if (n <= 0) return false;
		data += n;
		size -= static_cast<std::size_t>(n);
	}
	return true;
}

bool write_all(int fd, const char* data, std::size_t size) {
	while (size > 0) {
		const auto n = write(fd, data, size);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return false;
		data += n;
		size -= static_cast<std::size_t>(n);
	}
	return true;
}

// IPv4 clients appear as ::ffff:a.b.c.d on our socket.
bool same_address(const sockaddr_in6& a, const sockaddr_in6& b) { return std::memcmp(&a.sin6_addr, &b.sin6_addr, sizeof a.sin6_addr) == 0; }

class Session {
public:
	Session(int control, const Options& options) : control_{control}, options_{options} {}
	void run();

private:
	void reply(int code, std::string_view text) {
		const std::string line{std::to_string(code) + " " + std::string{text} + "\r\n"};
		alive_ = send_all(control_, line.data(), line.size()) && alive_;
	}
	void failed() { reply(errno == ENOSPC || errno == EDQUOT ? 452 : 550, std::strerror(errno)); }
	std::optional<std::string> read_line();
	void handle(const Command& command);
	void login(const std::string& password);
	void passive(bool extended);
	bool open_data(Fd& data);
	void finish(Fd& data, bool good);
	bool aborted();
	void list(const Command& command);
	void send_file(const std::string& path);
	void receive_file(const std::string& path, bool append);
	void rename_to(const std::string& path);

	int control_;
	const Options& options_;
	sockaddr_in6 peer_{};
	std::string buffer_;
	std::string user_;
	std::string directory_{"/"};
	std::string rename_;
	Fd listener_;
	off_t restart_{0};
	int failures_{0};
	bool known_{false};
	bool alive_{true};
	bool abort_{false};
};

std::optional<std::string> Session::read_line() {
	while (true) {
		if (const auto end = buffer_.find('\n'); end != std::string::npos) {
			std::string line{buffer_.substr(0, end)};
			buffer_.erase(0, end + 1);
			if (line.ends_with('\r')) line.pop_back();
			// Telnet signs that some clients send ahead of ABOR
			while (!line.empty() && static_cast<unsigned char>(line.front()) >= 0xF0) line.erase(0, 1);
			return line;
		}
		if (buffer_.size() > 8192) return std::nullopt;
		if (!wait_for(control_, POLLIN, kIdle)) {
			reply(421, "Idle for too long.");
			return std::nullopt;
		}
		char part[1024];
		const auto n = recv(control_, part, sizeof part, 0);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return std::nullopt;
		buffer_.append(part, static_cast<std::size_t>(n));
	}
}

void Session::run() {
	socklen_t size{sizeof peer_};
	if (getpeername(control_, reinterpret_cast<sockaddr*>(&peer_), &size) != 0) return;
	reply(220, "FTP server ready.");
	while (alive_) {
		const auto line = read_line();
		if (!line) break;
		handle(parse_command(*line));
	}
}

void Session::login(const std::string& password) {
	// The same work for a wrong name, so the time does not tell them apart.
	const bool usable{options_.hash.starts_with("$6$")};
	const char* made{crypt(password.c_str(), usable ? options_.hash.c_str() : "$6$nobody$")};
	if (usable && user_ == options_.user && made != nullptr && options_.hash == made) {
		known_ = true;
		return reply(230, "Welcome.");
	}
	sleep(1);
	reply(530, "Wrong name or password.");
	if (++failures_ >= 3) alive_ = false;
}

void Session::passive(bool extended) {
	sockaddr_in6 local{};
	socklen_t size{sizeof local};
	if (getsockname(control_, reinterpret_cast<sockaddr*>(&local), &size) != 0) return failed();
	if (!extended && !IN6_IS_ADDR_V4MAPPED(&local.sin6_addr)) return reply(425, "Use EPSV.");
	listener_.reset(socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0));
	const int yes{1};
	setsockopt(listener_.get(), SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
	const unsigned count{static_cast<unsigned>(options_.last_port - options_.first_port) + 1U};
	for (unsigned i{0}; i < count; ++i) {
		const unsigned port{options_.first_port + (static_cast<unsigned>(getpid()) + i) % count};
		local.sin6_port = htons(static_cast<std::uint16_t>(port));
		if (bind(listener_.get(), reinterpret_cast<const sockaddr*>(&local), sizeof local) != 0) continue;
		if (listen(listener_.get(), 1) != 0) continue;
		if (extended) return reply(229, "Ready (|||" + std::to_string(port) + "|)");
		const auto* a = &local.sin6_addr.s6_addr[12];
		char text[64];
		std::snprintf(text, sizeof text, "Ready (%d,%d,%d,%d,%u,%u).", a[0], a[1], a[2], a[3], port >> 8U, port & 255U);
		return reply(227, text);
	}
	listener_.reset();
	reply(425, "No free port.");
}

bool Session::open_data(Fd& data) {
	if (!listener_) {
		reply(425, "Use PASV or EPSV first.");
		return false;
	}
	reply(150, "Here it comes.");
	for (int tries{0}; tries < 5 && wait_for(listener_.get(), POLLIN, 20'000); ++tries) {
		sockaddr_in6 from{};
		socklen_t size{sizeof from};
		data.reset(accept4(listener_.get(), reinterpret_cast<sockaddr*>(&from), &size, SOCK_CLOEXEC));
		// Nobody else may take over the transfer.
		if (data && same_address(from, peer_)) break;
		data.reset();
	}
	listener_.reset();
	if (!data) reply(425, "No connection for the data.");
	return static_cast<bool>(data);
}

void Session::finish(Fd& data, bool good) {
	const int error{errno};
	data.reset();
	errno = error;
	if (abort_) {
		abort_ = false;
		reply(426, "Stopped.");
		return reply(226, "ABOR done.");
	}
	if (good) return reply(226, "Done.");
	if (error == ENOSPC || error == EDQUOT) return reply(452, "The disk is full.");
	reply(426, "The transfer broke off.");
}

// Looks for ABOR without taking anything else from the client.
bool Session::aborted() {
	if (!wait_for(control_, POLLIN, 0)) return false;
	char part[64];
	const auto n = recv(control_, part, sizeof part, MSG_PEEK | MSG_DONTWAIT);
	if (n == 0) return true;
	if (n < 0 || std::string_view{part, static_cast<std::size_t>(n)}.find("ABOR") == std::string_view::npos) return false;
	(void)read_line();
	abort_ = true;
	return true;
}

std::optional<Entry> describe(const std::string& path, std::string name) {
	struct stat s {};
	if (stat(path.c_str(), &s) != 0) return std::nullopt;
	if (!S_ISDIR(s.st_mode) && !S_ISREG(s.st_mode)) return std::nullopt;
	return Entry{std::move(name), S_ISDIR(s.st_mode), S_ISDIR(s.st_mode) ? 0 : static_cast<std::uint64_t>(s.st_size), s.st_mtime};
}

void Session::list(const Command& command) {
	std::string argument{command.argument};
	// "LIST -la": some clients take us for a shell.
	while (command.verb != "MLSD" && argument.starts_with('-')) {
		const auto space = argument.find(' ');
		argument = space == std::string::npos ? "" : argument.substr(space + 1);
	}
	const auto path = resolve(directory_, argument);
	DIR* directory{opendir(path.c_str())};
	if (directory == nullptr) return failed();
	std::string text;
	const auto now = std::time(nullptr);
	while (const dirent* d{readdir(directory)}) {
		const std::string name{d->d_name};
		if (name == "." || name == ".." || !printable(name)) continue;
		const auto entry = describe((path == "/" ? "" : path) + "/" + name, name);
		if (!entry) continue;
		text += command.verb == "NLST" ? name + "\r\n" : command.verb == "MLSD" ? facts_line(*entry) : list_line(*entry, now);
	}
	closedir(directory);
	Fd data;
	if (!open_data(data)) return;
	finish(data, send_all(data.get(), text.data(), text.size()));
}

void Session::send_file(const std::string& path) {
	const off_t from{restart_};
	restart_ = 0;
	const Fd file{open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)};
	if (!file) return failed();
	struct stat s {};
	if (fstat(file.get(), &s) != 0 || !S_ISREG(s.st_mode)) return reply(550, "Not a file.");
	if (lseek(file.get(), from, SEEK_SET) < 0) return failed();
	Fd data;
	if (!open_data(data)) return;
	std::vector<char> part(128 * 1024);
	while (true) {
		const auto n = read(file.get(), part.data(), part.size());
		if (n == 0) return finish(data, true);
		if (n < 0 || aborted() || !send_all(data.get(), part.data(), static_cast<std::size_t>(n))) return finish(data, false);
	}
}

void Session::receive_file(const std::string& path, bool append) {
	const off_t from{restart_};
	restart_ = 0;
	const Fd file{open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NONBLOCK | (append ? O_APPEND : 0), 0666)};
	if (!file) return failed();
	struct stat s {};
	if (fstat(file.get(), &s) != 0 || !S_ISREG(s.st_mode)) return reply(550, "Not a file.");
	if (!append && from > s.st_size) return reply(554, "The file is shorter than that.");
	Fd data;
	if (!open_data(data)) return;
	if (!append && (ftruncate(file.get(), from) != 0 || lseek(file.get(), from, SEEK_SET) < 0)) return finish(data, false);
	std::vector<char> part(128 * 1024);
	while (true) {
		errno = 0;
		if (aborted() || !wait_for(data.get(), POLLIN, kStalled)) return finish(data, false);
		const auto n = recv(data.get(), part.data(), part.size(), 0);
		if (n == 0) return finish(data, fsync(file.get()) == 0);
		if (n < 0 || !write_all(file.get(), part.data(), static_cast<std::size_t>(n))) return finish(data, false);
	}
}

void Session::rename_to(const std::string& path) {
	const std::string from{std::exchange(rename_, {})};
	if (from.empty()) return reply(503, "RNFR comes first.");
	if (rename(from.c_str(), path.c_str()) != 0) return failed();
	reply(250, "Renamed.");
}

void Session::handle(const Command& command) {
	const auto& [verb, argument] = command;
	if (argument.find('\0') != std::string::npos) return reply(501, "No.");

	if (verb == "QUIT") {
		reply(221, "Bye.");
		alive_ = false;
		return;
	}
	if (verb == "USER") {
		user_ = argument;
		known_ = false;
		return reply(331, "And the password?");
	}
	if (verb == "PASS") return login(argument);
	if (verb == "SYST") return reply(215, "UNIX Type: L8");
	if (verb == "NOOP" || verb == "ABOR") return reply(verb == "NOOP" ? 200 : 226, "Fine.");
	if (verb == "FEAT") {
		const std::string text{"211-Features:\r\n EPSV\r\n MDTM\r\n MLST type*;size*;modify*;\r\n REST STREAM\r\n SIZE\r\n TVFS\r\n UTF8\r\n211 End\r\n"};
		alive_ = send_all(control_, text.data(), text.size());
		return;
	}
	if (verb == "OPTS") return argument.starts_with("utf8") || argument.starts_with("UTF8") || argument.starts_with("MLST") ? reply(200, "Fine.") : reply(501, "No such option.");
	if (verb == "AUTH") return reply(502, "No encryption.");
	if (!known_) return reply(530, "Log in first.");

	if (verb == "TYPE" || verb == "MODE" || verb == "STRU" || verb == "ALLO") return reply(200, "Files are sent as they are.");
	if (verb == "PASV") return passive(false);
	if (verb == "EPSV") return passive(true);
	// The server never connects to an address that somebody names.
	if (verb == "PORT" || verb == "EPRT") return reply(502, "Use the passive mode.");
	if (verb == "PWD" || verb == "XPWD") return reply(257, quoted(directory_));
	if (verb == "LIST" || verb == "NLST" || verb == "MLSD") return list(command);
	if (verb == "REST") {
		off_t at{};
		const auto [end, error] = std::from_chars(argument.data(), argument.data() + argument.size(), at);
		if (error != std::errc{} || end != argument.data() + argument.size() || at < 0) return reply(501, "No number.");
		restart_ = at;
		return reply(350, "Goes on there.");
	}

	const bool up{verb == "CDUP" || verb == "XCUP"};
	const auto path = resolve(directory_, up ? ".." : argument);
	if (up || verb == "CWD" || verb == "XCWD") {
		struct stat s {};
		if (stat(path.c_str(), &s) != 0) return failed();
		if (!S_ISDIR(s.st_mode)) return reply(550, "Not a directory.");
		directory_ = path;
		return reply(250, "Changed.");
	}
	if (verb == "MLST") {
		const auto entry = describe(path, path);
		if (!entry) return reply(550, "No such file.");
		const std::string text{"250-Here:\r\n " + facts_line(*entry) + "250 End\r\n"};
		alive_ = send_all(control_, text.data(), text.size());
		return;
	}
	if (argument.empty()) {
		return reply(verb == "RETR" || verb == "STOR" || verb == "DELE" || verb == "MKD" || verb == "RMD" || verb == "SIZE" ? 501 : 502, "Not like that.");
	}
	if (verb == "SIZE" || verb == "MDTM") {
		const auto entry = describe(path, path);
		if (!entry || entry->directory) return reply(550, "Not a file.");
		return reply(213, verb == "SIZE" ? std::to_string(entry->size) : timestamp(entry->modified));
	}
	if (verb == "RETR") return send_file(path);

	const bool changes{verb == "STOR" || verb == "APPE" || verb == "DELE" || verb == "MKD" || verb == "XMKD" || verb == "RMD" || verb == "XRMD" || verb == "RNFR" ||
	                   verb == "RNTO"};
	if (!changes) return reply(502, "Unknown command.");
	if (options_.read_only) return reply(550, "Read-only.");
	if (!printable(path)) return reply(553, "Not with this name.");
	if (verb == "STOR" || verb == "APPE") return receive_file(path, verb == "APPE");
	if (verb == "RNTO") return rename_to(path);
	if (verb == "RNFR") {
		if (access(path.c_str(), F_OK) != 0) return failed();
		rename_ = path;
		return reply(350, "And the new name?");
	}
	if (verb == "DELE" && unlink(path.c_str()) != 0) return failed();
	if (verb.ends_with("RMD") && rmdir(path.c_str()) != 0) return failed();
	if (verb.ends_with("MKD")) {
		if (mkdir(path.c_str(), 0777) != 0) return failed();
		return reply(257, quoted(path));
	}
	reply(250, "Done.");
}

}  // namespace

void run_session(int control, const Options& options) { Session{control, options}.run(); }

}  // namespace ftpshare

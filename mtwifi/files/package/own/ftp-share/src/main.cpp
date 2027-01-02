// ftp-share serve <options>   the server
// ftp-share passwd <file>     reads a password from <file>.new, deletes that and keeps a hash in <file>

#include <crypt.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/capability.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <string>

#include "session.hpp"

namespace {

using ftpshare::Options;

constexpr int kSessions{16};
volatile sig_atomic_t stop{0};

int fail(const char* what) {
	std::fprintf(stderr, "ftp-share: %s: %s\n", what, std::strerror(errno));
	return 1;
}

std::string read_line(const char* path) {
	std::string text;
	if (std::FILE* f{std::fopen(path, "re")}) {
		char part[512];
		const auto n = std::fread(part, 1, sizeof part, f);
		text.assign(part, n);
		std::fclose(f);
	}
	return text.substr(0, text.find_first_of("\r\n"));
}

int set_password(const std::string& file) {
	const std::string source{file + ".new"};
	const std::string password{read_line(source.c_str())};
	unlink(source.c_str());
	if (password.size() < 8) {
		std::fprintf(stderr, "ftp-share: the password needs 8 characters or more\n");
		return 1;
	}
	unsigned char random[16];
	if (getrandom(random, sizeof random, 0) != static_cast<ssize_t>(sizeof random)) return fail("getrandom");
	std::string salt{"$6$"};
	for (const auto r : random) salt += "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"[r & 63U];
	const char* hash{crypt(password.c_str(), (salt + "$").c_str())};
	if (hash == nullptr || std::strncmp(hash, "$6$", 3) != 0) return fail("crypt");
	const int fd{open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)};
	if (fd < 0) return fail(file.c_str());
	const std::string line{std::string{hash} + "\n"};
	const bool written{write(fd, line.data(), line.size()) == static_cast<ssize_t>(line.size()) && fsync(fd) == 0};
	return close(fd) == 0 && written ? 0 : fail(file.c_str());
}

// Stays root, because the disks belong to root, but keeps only the right to ignore the
// permissions of files. With the changed root there is nothing but the disks to use it on.
bool lock_in(const std::string& root) {
	if (setgroups(0, nullptr) != 0 || chroot(root.c_str()) != 0 || chdir("/") != 0) return false;
	__user_cap_header_struct header{_LINUX_CAPABILITY_VERSION_3, 0};
	__user_cap_data_struct data[2]{};
	constexpr unsigned keep{(1U << CAP_DAC_OVERRIDE) | (1U << CAP_FOWNER)};
	data[0].effective = data[0].permitted = keep;
	return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && syscall(SYS_capset, &header, data) == 0;
}

bool number(const char* text, unsigned short& value) {
	const char* end{text + std::strlen(text)};
	const auto [at, error] = std::from_chars(text, end, value);
	return error == std::errc{} && at == end && value != 0;
}

int serve(int argc, char** argv) {
	Options options;
	std::string device;
	std::string password_file;
	unsigned short port{21};
	for (int i{2}; i < argc; ++i) {
		const std::string name{argv[i]};
		if (name == "--read-only") {
			options.read_only = true;
			continue;
		}
		if (++i == argc) return std::fprintf(stderr, "ftp-share: %s needs a value\n", name.c_str()), 1;
		const char* value{argv[i]};
		bool good{true};
		if (name == "--root") options.root = value;
		else if (name == "--user") options.user = value;
		else if (name == "--password-file") password_file = value;
		else if (name == "--device") device = value;
		else if (name == "--port") good = number(value, port);
		else if (name == "--first-port") good = number(value, options.first_port);
		else if (name == "--last-port") good = number(value, options.last_port);
		else good = false;
		if (!good) return std::fprintf(stderr, "ftp-share: %s %s makes no sense\n", name.c_str(), value), 1;
	}
	options.hash = read_line(password_file.c_str());
	if (options.root.empty() || options.user.empty() || options.last_port < options.first_port) {
		std::fprintf(stderr, "ftp-share: --root, --user and --password-file are needed\n");
		return 1;
	}

	const int server{socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0)};
	if (server < 0) return fail("socket");
	const int yes{1};
	const int no{0};
	setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
	setsockopt(server, IPPROTO_IPV6, IPV6_V6ONLY, &no, sizeof no);
	// Only devices at home, also when the firewall is off.
	if (!device.empty() && setsockopt(server, SOL_SOCKET, SO_BINDTODEVICE, device.c_str(), static_cast<socklen_t>(device.size() + 1)) != 0) return fail(device.c_str());
	sockaddr_in6 local{};
	local.sin6_family = AF_INET6;
	local.sin6_port = htons(port);
	if (bind(server, reinterpret_cast<const sockaddr*>(&local), sizeof local) != 0 || listen(server, 8) != 0) return fail("bind");

	struct sigaction action {};
	action.sa_handler = [](int) { stop = 1; };
	sigaction(SIGTERM, &action, nullptr);
	sigaction(SIGINT, &action, nullptr);
	action.sa_handler = [](int) {};  // interrupts accept(), to collect the process
	sigaction(SIGCHLD, &action, nullptr);

	int sessions{0};
	while (stop == 0) {
		const int client{accept4(server, nullptr, nullptr, SOCK_CLOEXEC)};
		while (waitpid(-1, nullptr, WNOHANG) > 0) --sessions;
		if (client < 0) {
			if (errno != EINTR && errno != ECONNABORTED) {
				fail("accept");
				sleep(1);
			}
			continue;
		}
		const pid_t child{sessions < kSessions ? fork() : -1};
		if (child == 0) {
			signal(SIGTERM, SIG_DFL);
			signal(SIGCHLD, SIG_DFL);
			prctl(PR_SET_PDEATHSIG, SIGTERM);
			close(server);
			if (!lock_in(options.root)) _exit(fail("lock_in"));
			setsockopt(client, SOL_SOCKET, SO_KEEPALIVE, &yes, sizeof yes);
			ftpshare::run_session(client, options);
			shutdown(client, SHUT_RDWR);
			_exit(0);
		}
		if (child > 0) ++sessions;
		close(client);
	}
	return 0;
}

}  // namespace

int main(int argc, char** argv) {
	if (argc == 3 && std::strcmp(argv[1], "passwd") == 0) return set_password(argv[2]);
	if (argc > 2 && std::strcmp(argv[1], "serve") == 0) return serve(argc, argv);
	std::fprintf(stderr, "usage: ftp-share serve --root <directory> --user <name> --password-file <file> [--device <br-lan>] [--port <21>] [--read-only]\n"
	                     "       ftp-share passwd <file>\n");
	return 1;
}

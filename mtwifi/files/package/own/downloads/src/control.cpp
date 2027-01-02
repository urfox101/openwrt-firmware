#include "control.hpp"

#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace downloads {
namespace {

constexpr std::size_t kLongest{5 * 1024 * 1024};
volatile sig_atomic_t stop{0};

int fail(const std::string& what) {
	std::fprintf(stderr, "downloads: %s: %s\n", what.c_str(), std::strerror(errno));
	return 1;
}

bool address(const std::string& path, sockaddr_un& a) {
	a.sun_family = AF_UNIX;
	if (path.size() >= sizeof a.sun_path) return false;
	std::memcpy(a.sun_path, path.c_str(), path.size() + 1);
	return true;
}

// Everything until the other side has nothing more to say.
std::string receive(int fd) {
	std::string text;
	char part[16384];
	while (text.size() <= kLongest) {
		const auto n = recv(fd, part, sizeof part, 0);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		text.append(part, static_cast<std::size_t>(n));
	}
	return text;
}

bool send_all(int fd, std::string_view text) {
	while (!text.empty()) {
		const auto n = send(fd, text.data(), text.size(), MSG_NOSIGNAL);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return false;
		text.remove_prefix(static_cast<std::size_t>(n));
	}
	return true;
}

}  // namespace

int serve(Settings settings, const std::string& socket_path) {
	struct sigaction action {};
	action.sa_handler = [](int) { stop = 1; };
	sigaction(SIGTERM, &action, nullptr);
	sigaction(SIGINT, &action, nullptr);
	action.sa_handler = [](int) {};  // wakes poll()
	sigaction(SIGCHLD, &action, nullptr);
	signal(SIGPIPE, SIG_IGN);

	umask(0077);
	if (mkdir(settings.state.c_str(), 0700) != 0 && errno != EEXIST) return fail(settings.state);
	const Fd server{socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)};
	sockaddr_un a{};
	if (!server || !address(socket_path, a)) return fail("socket");
	unlink(socket_path.c_str());
	if (bind(server.get(), reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0 || listen(server.get(), 8) != 0) return fail(socket_path);

	Manager manager{std::move(settings)};
	manager.load();
	while (stop == 0) {
		manager.work();
		std::vector<pollfd> wait{{server.get(), POLLIN, 0}};
		for (const int fd : manager.outputs()) wait.push_back({fd, POLLIN, 0});
		if (poll(wait.data(), wait.size(), 2000) <= 0) continue;
		// A process that has ended keeps its pipe ready for a moment.
		if ((wait[0].revents & POLLIN) == 0) {
			usleep(50'000);
			continue;
		}
		const Fd client{accept4(server.get(), nullptr, nullptr, SOCK_CLOEXEC)};
		if (!client) continue;
		const timeval patience{5, 0};
		setsockopt(client.get(), SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof patience);
		setsockopt(client.get(), SOL_SOCKET, SO_SNDTIMEO, &patience, sizeof patience);
		const auto text = receive(client.get());
		const auto end = text.find('\n');
		if (end == std::string::npos) continue;
		const std::string_view view{text};
		send_all(client.get(), manager.command(view.substr(0, end), view.substr(end + 1)));
	}
	manager.stop_all();
	unlink(socket_path.c_str());
	return 0;
}

int ask(const std::string& socket_path, std::string_view line, std::string_view data) {
	if (line.contains('\n')) return std::fprintf(stderr, "downloads: only one line\n"), 1;
	const Fd fd{socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)};
	sockaddr_un a{};
	if (!fd || !address(socket_path, a) || connect(fd.get(), reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
		std::fprintf(stderr, "downloads: the service does not run\n");
		return 1;
	}
	if (!send_all(fd.get(), std::string{line} + "\n") || !send_all(fd.get(), data)) return fail("send");
	shutdown(fd.get(), SHUT_WR);
	const auto answer = receive(fd.get());
	if (!answer.starts_with("ok")) {
		std::fprintf(stderr, "downloads: %s", answer.starts_with("error ") ? answer.c_str() + 6 : "no answer\n");
		return 1;
	}
	const std::string_view rest{std::string_view{answer}.substr(2)};
	const auto text = rest.substr(rest.find_first_not_of(" \n") == std::string_view::npos ? rest.size() : 1);
	std::fwrite(text.data(), 1, text.size(), stdout);
	return 0;
}

}  // namespace downloads

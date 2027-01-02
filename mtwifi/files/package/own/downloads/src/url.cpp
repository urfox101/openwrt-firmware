#include "url.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>

#include "system.hpp"
#include "torrent.hpp"

namespace downloads {
namespace {

volatile sig_atomic_t stop{0};

std::uint64_t size_of(const std::string& path) {
	struct stat s {};
	return stat(path.c_str(), &s) == 0 ? static_cast<std::uint64_t>(s.st_size) : 0;
}

// The full size, from the headers that curl passes on.
void read_header(std::string line, std::uint64_t at, std::uint64_t& size) {
	std::ranges::transform(line, line.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
	const auto number = [&](std::string_view text, std::uint64_t add) {
		while (text.starts_with(' ')) text.remove_prefix(1);
		std::uint64_t value{};
		if (std::from_chars(text.data(), text.data() + text.size(), value).ec == std::errc{}) size = value + add;
	};
	if (line.starts_with("http/")) size = 0;
	if (line.starts_with("content-length:") && size == 0) number(std::string_view{line}.substr(15), at);
	if (line.starts_with("content-range:") && line.contains('/')) number(std::string_view{line}.substr(line.rfind('/') + 1), 0);
}

struct Result {
	int code{0};
	std::string error;
};

Result run_curl(const std::string& url, const std::string& part, unsigned down_kb, Progress& state, int progress) {
	int settings[2];
	int headers[2];
	int errors[2];
	if (pipe2(settings, O_CLOEXEC) != 0 || pipe2(headers, O_CLOEXEC) != 0 || pipe2(errors, O_CLOEXEC) != 0) return {-1, std::strerror(errno)};
	Fd in{settings[0]};
	Fd to{settings[1]};
	Fd header{headers[0]};
	Fd header_in{headers[1]};
	Fd error{errors[0]};
	Fd error_in{errors[1]};
	const std::uint64_t start{size_of(part)};
	const std::string limit{std::to_string(down_kb) + "k"};
	const pid_t child{fork()};
	if (child < 0) return {-1, std::strerror(errno)};
	if (child == 0) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		dup2(in.get(), STDIN_FILENO);
		dup2(header_in.get(), STDOUT_FILENO);
		dup2(error_in.get(), STDERR_FILENO);
		execlp("curl", "curl", "-q", "-g", "-s", "-S", "-f", "-L", "--max-redirs", "10", "--proto", "=http,https,ftp,ftps", "--proto-redir", "=http,https", "--connect-timeout", "30",
		       "--speed-limit", "1", "--speed-time", "120", "--limit-rate", down_kb != 0 ? limit.c_str() : "0", "-C", "-", "-D", "-", "-o", part.c_str(), "-K", "/dev/stdin", nullptr);
		_exit(127);
	}
	in.reset();
	header_in.reset();
	error_in.reset();
	// Not as an argument: it can contain a password, and everybody can see the arguments.
	std::string line{"url = \""};
	for (const char c : url) line.append(c == '"' || c == '\\' ? 1 : 0, '\\').append(1, c);
	line += "\"\n";
	(void)!write(to.get(), line.data(), line.size());
	to.reset();

	Result result;
	std::string text;
	std::array<pollfd, 2> wait{{{header.get(), POLLIN, 0}, {error.get(), POLLIN, 0}}};
	std::int64_t reported{0};
	while (wait[0].fd >= 0 || wait[1].fd >= 0) {
		if (stop != 0) kill(child, SIGTERM);
		poll(wait.data(), wait.size(), 1000);
		for (std::size_t i{0}; i < wait.size(); ++i) {
			if (wait[i].fd < 0 || wait[i].revents == 0) continue;
			char part_text[4096];
			const auto n = read(wait[i].fd, part_text, sizeof part_text);
			if (n <= 0) {
				wait[i].fd = -1;
			} else if (i == 1) {
				if (result.error.size() < 400) result.error.append(part_text, static_cast<std::size_t>(n));
			} else {
				text.append(part_text, static_cast<std::size_t>(n));
				for (auto end = text.find('\n'); end != std::string::npos; end = text.find('\n')) {
					read_header(text.substr(0, end), start, state.size);
					text.erase(0, end + 1);
				}
				if (text.size() > 65536) text.clear();
			}
		}
		if (now_ms() - reported < 2000) continue;
		reported = now_ms();
		state.done = size_of(part);
		report(progress, state);
	}
	int status{0};
	while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
	}
	result.code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	while (!result.error.empty() && result.error.back() == '\n') result.error.pop_back();
	return result;
}

}  // namespace

bool usable_url(std::string_view url) {
	if (url.size() > 4000 || std::ranges::any_of(url, [](char c) { return static_cast<unsigned char>(c) <= 32 || c == 127; })) return false;
	return std::ranges::any_of(std::array<std::string_view, 4>{"http://", "https://", "ftp://", "ftps://"}, [&](auto start) { return url.starts_with(start) && url.size() > start.size(); });
}

std::string name_of(std::string_view url) {
	const auto host = url.find("://") + 3;
	url = url.substr(0, url.find_first_of("?#"));
	const auto slash = url.rfind('/');
	return safe_name(slash < host || slash == std::string_view::npos ? "" : percent_decode(url.substr(slash + 1)));
}

int run_url(const std::string& url, const std::string& directory, const std::string& name, unsigned down_kb, int progress) {
	struct sigaction action {};
	action.sa_handler = [](int) { stop = 1; };
	sigaction(SIGTERM, &action, nullptr);
	sigaction(SIGINT, &action, nullptr);
	signal(SIGPIPE, SIG_IGN);

	const std::string part{directory + "/" + name + ".part"};
	Progress state{.state = "active", .name = name};
	int tries{0};
	while (stop == 0) {
		const auto before = size_of(part);
		const auto result = run_curl(url, part, down_kb, state, progress);
		state.done = size_of(part);
		if (result.code == 0) {
			// An empty answer leaves no file behind.
			const Fd fd{open(part.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0666)};
			if (!fd || fsync(fd.get()) != 0 || std::rename(part.c_str(), (directory + "/" + name).c_str()) != 0) {
				state.error = std::strerror(errno);
				break;
			}
			state.state = "done";
			state.size = state.done;
			report(progress, state);
			return 0;
		}
		if (stop != 0) return 2;
		// The server cannot go on in the middle.
		if ((result.code == 33 || result.code == 36) && before > 0 && tries++ < 3) {
			unlink(part.c_str());
			continue;
		}
		if (state.done > before) tries = 0;
		constexpr std::array passing{5, 6, 7, 18, 28, 35, 52, 55, 56, 92};
		if (!std::ranges::contains(passing, result.code) || ++tries > 8) {
			state.error = result.code == 127 ? "curl is missing" : result.error.empty() ? "curl ended with " + std::to_string(result.code) : result.error;
			break;
		}
		for (int i{0}; i < 5 * tries && stop == 0; ++i) sleep(1);
	}
	if (stop != 0) return 2;
	state.state = "failed";
	report(progress, state);
	return 1;
}

}  // namespace downloads

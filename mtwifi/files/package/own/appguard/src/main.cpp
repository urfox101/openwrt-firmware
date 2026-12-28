// appguard <rules file> <first queue> <mark> <usage file>
//
// nftables sends the first packets of the connections of person n to the queue
// <first queue> + n. A connection to something this person may not use goes on
// with <mark> set, and the rules behind refuse it. If this program is not
// running, everything passes.

#include "flows.hpp"
#include "queue.hpp"
#include "rules.hpp"
#include "usage.hpp"

#include <poll.h>
#include <signal.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>

namespace {

struct Close {
	void operator()(std::FILE *f) const { std::fclose(f); }
};

bool read_file(const char *path, std::string &out) {
	const std::unique_ptr<std::FILE, Close> f(std::fopen(path, "re"));
	if (!f)
		return false;
	char part[4096];
	std::size_t n = 0;
	while ((n = std::fread(part, 1, sizeof part, f.get())) > 0)
		out.append(part, n);
	return std::ferror(f.get()) == 0;
}

// Whoever reads it finds the old file or the new one, never half of it.
bool write_file(const std::string &path, const std::string &text) {
	const std::string fresh = path + ".new";
	std::unique_ptr<std::FILE, Close> f(std::fopen(fresh.c_str(), "we"));
	if (!f)
		return false;
	const bool written = std::fwrite(text.data(), 1, text.size(), f.get()) == text.size();
	return std::fclose(f.release()) == 0 && written && std::rename(fresh.c_str(), path.c_str()) == 0;
}

std::int64_t steady() {
	timespec t{};
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

int fail(const char *what) {
	std::fprintf(stderr, "appguard: %s: %s\n", what, std::strerror(errno));
	return 1;
}

} // namespace

int main(int argc, char **argv) {
	if (argc != 5) {
		std::fprintf(stderr, "usage: appguard <rules file> <first queue> <mark> <usage file>\n");
		return 1;
	}
	const unsigned long first = std::strtoul(argv[2], nullptr, 0);
	const auto mark = static_cast<std::uint32_t>(std::strtoul(argv[3], nullptr, 0));
	const std::string usage_file = argv[4];

	std::string text;
	if (!read_file(argv[1], text))
		return fail(argv[1]);
	appguard::Rules rules;
	if (const auto loaded = rules.load(text); !loaded) {
		std::fprintf(stderr, "appguard: %s: line %zu makes no sense\n", argv[1], loaded.error());
		return 1;
	}

	sigset_t signals;
	sigemptyset(&signals);
	sigaddset(&signals, SIGTERM);
	sigaddset(&signals, SIGINT);
	sigprocmask(SIG_BLOCK, &signals, nullptr);
	const int stop = signalfd(-1, &signals, SFD_CLOEXEC);
	if (stop < 0)
		return fail("signalfd");

	appguard::Queue queue;
	if (!queue.open())
		return fail("netlink");
	for (const unsigned person : rules.persons())
		if (!queue.bind(static_cast<std::uint16_t>(first + person)))
			return fail("queue");

	appguard::Flows flows;
	appguard::Usage usage;
	const auto judge = [&](const appguard::Packet &p) {
		const auto segment = appguard::read_segment(p.data);
		if (!segment)
			return p.mark;
		const auto target = flows.add(*segment, steady());
		if (target.status != appguard::Status::found)
			return p.mark;
		const unsigned person = p.queue - static_cast<unsigned>(first);
		const auto verdict = rules.judge(person, target.name);
		usage.add(person, verdict, std::time(nullptr));
		return verdict.block ? p.mark | mark : p.mark;
	};

	std::int64_t written = -100;
	pollfd wait[2] = {{queue.fd(), POLLIN, 0}, {stop, POLLIN, 0}};
	while (true) {
		// Not more often than every five seconds: a page reads it, nothing else.
		const std::int64_t due = written + 5 - steady();
		if (usage.changed() && due <= 0) {
			if (!write_file(usage_file, usage.json(std::time(nullptr))))
				fail(usage_file.c_str());
			written = steady();
		}
		const int timeout = usage.changed() ? static_cast<int>(due > 0 ? due * 1000 : 0) : -1;
		if (poll(wait, 2, timeout) < 0 && errno != EINTR)
			return fail("poll");
		if (wait[1].revents != 0)
			break;
		if (wait[0].revents != 0 && !queue.receive(judge))
			return fail("netlink");
	}
	unlink(usage_file.c_str());
	return 0;
}

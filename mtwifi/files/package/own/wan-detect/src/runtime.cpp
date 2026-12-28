#include "runtime.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <cstdio>
#include <ctime>
#include <fstream>

#include "json.hpp"

namespace wandetect {
namespace {

constexpr const char* kWatcherLock{"/var/run/wan-detect/watch.lock"};
constexpr const char* kStatus{"/var/run/wan-detect/status"};
constexpr const char* kLinks{"/var/run/wan-detect/links"};
constexpr const char* kWorkedDirectory{"/etc/wan-detect"};
constexpr const char* kWorked{"/etc/wan-detect/worked"};

bool write_all_fd(int fd, std::string_view text) {
	std::size_t done{0};
	while (done < text.size()) {
		const ssize_t n{::write(fd, text.data() + done, text.size() - done)};
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return false;
		done += static_cast<std::size_t>(n);
	}
	return true;
}

bool replace_file(const std::string& path, const std::string& text, bool durable = false) {
	const std::string next{path + ".new"};
	::unlink(next.c_str());
	UniqueFd fd{::open(next.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
	if (!fd) return false;
	const bool ok{write_all_fd(fd.get(), text) && (!durable || ::fsync(fd.get()) == 0)};
	fd.reset();
	if (!ok || ::rename(next.c_str(), path.c_str()) != 0) {
		::unlink(next.c_str());
		return false;
	}
	if (durable) {
		const auto slash = path.rfind('/');
		if (slash != std::string::npos && slash != 0) {
			const UniqueFd parent{::open(path.substr(0, slash).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
			if (parent) ::fsync(parent.get());
		}
	}
	return true;
}

// Lines of "name value". A value may be empty.
std::map<std::string, std::string> read_lines(const char* path) {
	std::map<std::string, std::string> result;
	std::ifstream file{path};
	std::string line;
	while (std::getline(file, line)) {
		const std::size_t space{line.find(' ')};
		if (space != std::string::npos) result.insert_or_assign(line.substr(0, space), line.substr(space + 1));
	}
	return result;
}

std::optional<long long> number(const std::map<std::string, std::string>& lines, const std::string& name) {
	const auto found = lines.find(name);
	if (found == lines.end() || found->second.empty() || found->second.size() > 18 || found->second.find_first_not_of("0123456789") != std::string::npos)
		return std::nullopt;
	long long value{0};
	const auto* first = found->second.data();
	const auto* last = first + found->second.size();
	const auto [ptr, ec] = std::from_chars(first, last, value);
	if (ec != std::errc{} || ptr != last) return std::nullopt;
	return value;
}

std::string text(const std::map<std::string, std::string>& lines, const std::string& name) {
	const auto found = lines.find(name);
	return found == lines.end() ? std::string{} : found->second;
}

}  // namespace

bool make_run_directory() { return ::mkdir(kRunDirectory.data(), 0700) == 0 || errno == EEXIST; }

UniqueFd lock_watcher() {
	if (!make_run_directory()) return {};
	UniqueFd fd{::open(kWatcherLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600)};
	if (fd && ::flock(fd.get(), LOCK_EX | LOCK_NB) != 0) fd.reset();
	return fd;
}

Seconds uptime() {
	timespec time{};
	::clock_gettime(CLOCK_BOOTTIME, &time);
	return Seconds{time.tv_sec};
}

void write_status(const Status& status) {
	std::string out{"state " + std::string{state_text(status.state)} + "\n"};
	out += "wan " + status.wan + "\n";
	out += "type " + std::string{service_text(status.service)} + "\n";
	out += "reason " + status.reason + "\n";
	out += "since " + std::to_string(status.since.count()) + "\n";
	if (status.last_change) out += "last_change " + std::to_string(status.last_change->count()) + "\n";
	(void)replace_file(kStatus, out);
}

std::string status_json() {
	bool running{false};
	// Only looks: a run as an ordinary command must not get in the way of the watcher.
	if (const UniqueFd fd{::open(kWatcherLock, O_RDONLY | O_CLOEXEC)}; fd) running = ::flock(fd.get(), LOCK_SH | LOCK_NB) != 0 && errno == EWOULDBLOCK;
	const auto lines = running ? read_lines(kStatus) : std::map<std::string, std::string>{};
	const auto or_null = [](const std::string& value) { return value.empty() ? std::string{"null"} : json_quote(value); };
	const long long boot{static_cast<long long>(::time(nullptr)) - static_cast<long long>(uptime().count())};
	const auto epoch = [&](const char* name) {
		const auto value = number(lines, name);
		return value ? std::to_string(boot + *value) : std::string{"null"};
	};
	const std::string state{text(lines, "state")};
	std::string out{running ? "{\"running\":true" : "{\"running\":false"};
	out += ",\"state\":" + json_quote(state.empty() ? "idle" : state);
	out += ",\"wan\":" + or_null(text(lines, "wan"));
	out += ",\"type\":" + or_null(text(lines, "type"));
	out += ",\"since\":" + epoch("since");
	out += ",\"last_change\":" + epoch("last_change");
	out += ",\"reason\":" + or_null(text(lines, "reason")) + "}";
	return out;
}

Memory read_memory() {
	Memory memory;
	const std::string worked{text(read_lines(kWorked), "worked")};
	if (is_jack(worked)) memory.worked = worked;
	const auto lines = read_lines(kLinks);
	// Newer than the flash, which is written a minute later.
	if (const std::string recent{text(lines, "worked")}; is_jack(recent)) memory.worked = recent;
	for (const auto jack : kJacks) {
		const std::string name{jack};
		if (const auto changes = number(lines, name)) memory.links.emplace(name, static_cast<std::uint64_t>(*changes));
	}
	return memory;
}

void write_links(const Memory& memory) {
	std::string out{"worked " + memory.worked + "\n"};
	for (const auto& [name, changes] : memory.links) out += name + " " + std::to_string(changes) + "\n";
	(void)replace_file(kLinks, out);
}

void write_worked(const std::string& jack) {
	if (text(read_lines(kWorked), "worked") == jack) return;
	(void)::mkdir(kWorkedDirectory, 0755);
	(void)replace_file(kWorked, "worked " + jack + "\n", true);
}

}  // namespace wandetect

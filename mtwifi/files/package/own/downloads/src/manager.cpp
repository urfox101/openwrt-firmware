#include "manager.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>

#include "url.hpp"

namespace downloads {
namespace {

constexpr std::array<std::string_view, 5> kStates{"queued", "active", "paused", "done", "failed"};
constexpr std::size_t kTasks{200};
constexpr std::size_t kTorrent{4 * 1024 * 1024};

std::string_view name(Task::State state) { return kStates[static_cast<std::size_t>(state)]; }

bool is_magnet(std::string_view source) { return source.starts_with("magnet:"); }

// For good: a hole in the code that talks to strangers should lead nowhere.
bool become(unsigned uid, unsigned gid) {
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return false;
	if (getuid() != 0) return true;
	return setgroups(0, nullptr) == 0 && setresgid(gid, gid, gid) == 0 && setresuid(uid, uid, uid) == 0;
}

}  // namespace

void Manager::load() {
	const auto text = read_file(settings_.state + "/queue", 4 * 1024 * 1024).value_or("");
	std::string_view rest{text};
	while (!rest.empty()) {
		const auto end = rest.find('\n');
		const auto line = rest.substr(0, end);
		rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
		// number, state, source, name; separated by tabs, which none of them contains
		std::array<std::string_view, 4> fields;
		std::size_t at{0};
		for (std::size_t i{0}; i < 4; ++i) {
			const auto tab = i < 3 ? line.find('\t', at) : std::string_view::npos;
			fields[i] = line.substr(at, tab == std::string_view::npos ? tab : tab - at);
			if (tab == std::string_view::npos) break;
			at = tab + 1;
		}
		Task task;
		const auto state = std::ranges::find(kStates, fields[1]);
		if (std::from_chars(fields[0].data(), fields[0].data() + fields[0].size(), task.id).ec != std::errc{} || state == kStates.end()) continue;
		task.state = static_cast<Task::State>(state - kStates.begin());
		if (task.state == Task::State::active) task.state = Task::State::queued;
		task.source = fields[2];
		task.name = task.progress.name = fields[3];
		last_ = std::max(last_, task.id);
		tasks_.push_back(std::move(task));
	}
}

void Manager::save() const {
	std::string text;
	for (const auto& task : tasks_) {
		// What runs is queued after a restart; writing that down now saves writing twice.
		const auto state = task.state == Task::State::active ? Task::State::queued : task.state;
		text += std::to_string(task.id) + "\t" + std::string{name(state)} + "\t" + task.source + "\t" + task.name + "\n";
	}
	const auto path = settings_.state + "/queue";
	if (read_file(path, 4 * 1024 * 1024) != text && !write_file(path, text)) std::fprintf(stderr, "downloads: cannot save the queue: %s\n", std::strerror(errno));
}

bool Manager::ready() {
	// Without a disk this directory does not exist, and cannot be created there.
	struct stat s {};
	problem_.clear();
	if (settings_.mount.empty() || stat(settings_.mount.c_str(), &s) != 0) {
		problem_ = "no disk";
		return false;
	}
	const bool created{mkdir(directory().c_str(), 0775) == 0};
	const Fd fd{open(directory().c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
	if (!fd) {
		problem_ = std::strerror(errno);
		return false;
	}
	// File systems without owners refuse; there the disk as a whole belongs to the user.
	if (created && getuid() == 0) (void)!fchown(fd.get(), settings_.uid, settings_.gid);
	return true;
}

std::string Manager::free_name(const std::string& wanted) const {
	const auto taken = [&](const std::string& candidate) {
		struct stat s {};
		const auto path = directory() + "/" + candidate;
		return lstat(path.c_str(), &s) == 0 || lstat((path + ".part").c_str(), &s) == 0 ||
		       std::ranges::any_of(tasks_, [&](const Task& task) { return task.name == candidate && task.state != Task::State::done; });
	};
	const auto dot = wanted.rfind('.');
	const bool split{dot != std::string::npos && dot != 0};
	std::string candidate{wanted};
	for (int i{2}; i < 1000 && taken(candidate); ++i) {
		candidate = wanted.substr(0, split ? dot : wanted.size()) + " (" + std::to_string(i) + ")" + (split ? wanted.substr(dot) : "");
	}
	return candidate;
}

std::string Manager::add(std::string source, std::string_view torrent) {
	if (tasks_.size() >= kTasks) return "error the list is full\n";
	Task task;
	task.id = last_ + 1;
	if (!torrent.empty()) {
		const auto parsed = parse_torrent(torrent);
		if (!parsed) return "error not a torrent file\n";
		task.name = parsed->name;
		if (!write_file(torrent_file(task), torrent)) return std::string{"error "} + std::strerror(errno) + "\n";
	} else if (is_magnet(source)) {
		const auto parsed = parse_magnet(source);
		if (!parsed || source.size() > 8000 || std::ranges::any_of(source, [](char c) { return static_cast<unsigned char>(c) <= 32; })) return "error not a magnet link\n";
		task.name = parsed->name;
	} else {
		if (!usable_url(source)) return "error not an address\n";
		task.name = free_name(name_of(source));
	}
	last_ = task.id;
	task.source = std::move(source);
	task.progress.name = task.name;
	tasks_.push_back(std::move(task));
	save();
	return "ok " + std::to_string(last_) + "\n";
}

void Manager::start(Task& task) {
	int ends[2];
	if (pipe2(ends, O_CLOEXEC | O_NONBLOCK) != 0) return;
	task.output.reset(ends[0]);
	const Fd in{ends[1]};
	std::optional<Torrent> torrent;
	if (task.source.empty()) {
		const auto text = read_file(torrent_file(task), kTorrent);
		if (text) torrent = parse_torrent(*text);
	} else if (is_magnet(task.source)) {
		torrent = parse_magnet(task.source);
	}
	const bool url{!task.source.empty() && !is_magnet(task.source)};
	if (!url && !torrent) {
		task.state = Task::State::failed;
		task.progress.error = "the torrent file is gone";
		return save();
	}
	const pid_t child{fork()};
	if (child < 0) return;
	if (child == 0) {
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		signal(SIGCHLD, SIG_DFL);
		dup2(in.get(), 3);
		syscall(SYS_close_range, 4U, ~0U, 0U);
		fcntl(3, F_SETFD, FD_CLOEXEC);
		setpriority(PRIO_PROCESS, 0, 10);
		umask(0002);
		if (!become(settings_.uid, settings_.gid) || chdir(directory().c_str()) != 0) {
			report(3, {.state = "failed", .name = task.name, .error = std::strerror(errno)});
			_exit(1);
		}
		_exit(url ? run_url(task.source, ".", task.name, settings_.limits.down_kb, 3) : run_torrent(std::move(*torrent), ".", settings_.limits, 3));
	}
	task.process = child;
	task.state = Task::State::active;
	task.progress = {.state = "active", .name = task.name};
	task.text.clear();
	task.speed = 0;
	task.measured = 0;
}

void Manager::read(Task& task) {
	char part[4096];
	while (task.output) {
		const auto n = ::read(task.output.get(), part, sizeof part);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		task.text.append(part, static_cast<std::size_t>(n));
		for (auto end = task.text.find("\n\n"); end != std::string::npos; end = task.text.find("\n\n")) {
			auto progress = progress_from(std::string_view{task.text}.substr(0, end + 1));
			task.text.erase(0, end + 2);
			const auto now = now_ms();
			if (task.measured != 0 && now > task.measured && progress.state == "active" && task.progress.state == "active") {
				const auto more = progress.done > task.progress.done ? progress.done - task.progress.done : 0;
				// Smoothed: the disk and the network work in portions.
				task.speed = (task.speed * 2 + more * 1000 / static_cast<std::uint64_t>(now - task.measured)) / 3;
			}
			if (task.progress.state != progress.state || now - task.measured >= 1000) task.measured = now;
			task.progress = std::move(progress);
		}
		if (task.text.size() > 65536) task.text.clear();
	}
}

void Manager::finish(Task& task, int status) {
	read(task);
	task.output.reset();
	task.process = -1;
	task.speed = 0;
	struct stat s {};
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
		task.state = Task::State::done;
		if (task.source.empty()) unlink(torrent_file(task).c_str());
	} else if (stat(settings_.mount.c_str(), &s) != 0 || (WIFEXITED(status) && WEXITSTATUS(status) == 2)) {
		// Somebody pulled the disk out. It goes on when it comes back.
		task.state = Task::State::queued;
	} else {
		task.state = Task::State::failed;
		if (task.progress.error.empty()) task.progress.error = "the process ended";
	}
	if (!task.progress.name.empty() && (task.source.empty() || is_magnet(task.source))) task.name = safe_name(task.progress.name);
	save();
}

void Manager::work() {
	std::size_t active{0};
	for (auto& task : tasks_) {
		if (task.process < 0) continue;
		read(task);
		int status{0};
		if (waitpid(task.process, &status, WNOHANG) == task.process) {
			finish(task, status);
		} else {
			++active;
		}
	}
	for (auto& task : tasks_) {
		if (active >= settings_.active) break;
		if (task.state != Task::State::queued) continue;
		if (!ready()) break;
		start(task);
		if (task.process > 0) ++active;
	}
}

// Gives it a moment to close its files.
void Manager::halt(Task& task) {
	if (task.process < 0) return;
	kill(task.process, SIGTERM);
	for (int i{0}; i < 50; ++i) {
		if (waitpid(task.process, nullptr, WNOHANG) == task.process) {
			task.process = -1;
			break;
		}
		usleep(100'000);
	}
	if (task.process > 0) {
		kill(task.process, SIGKILL);
		waitpid(task.process, nullptr, 0);
		task.process = -1;
	}
	task.output.reset();
	task.speed = 0;
}

void Manager::stop_all() {
	for (const auto& task : tasks_) {
		if (task.process > 0) kill(task.process, SIGTERM);
	}
	for (auto& task : tasks_) halt(task);
}

std::vector<int> Manager::outputs() const {
	std::vector<int> result;
	for (const auto& task : tasks_) {
		if (task.output) result.push_back(task.output.get());
	}
	return result;
}

std::string Manager::list() const {
	std::string out{"ok\n{\"problem\":" + json_text(problem_)};
	struct statvfs space {};
	if (!settings_.mount.empty() && statvfs(settings_.mount.c_str(), &space) == 0) {
		out += ",\"directory\":" + json_text(directory()) + ",\"free\":" + std::to_string(std::uint64_t{space.f_bavail} * space.f_frsize);
	}
	out += ",\"tasks\":[";
	for (const auto& task : tasks_) {
		const auto& p = task.progress;
		if (out.back() == '}') out += ',';
		const std::string_view kind{task.source.empty() ? "torrent" : is_magnet(task.source) ? "magnet" : "url"};
		out += "{\"id\":" + std::to_string(task.id) + ",\"kind\":\"" + std::string{kind} + "\",\"state\":\"" + std::string{name(task.state)} + "\",\"phase\":" + json_text(p.state) +
		       ",\"name\":" + json_text(p.name.empty() ? task.name : p.name) + ",\"size\":" + std::to_string(p.size) + ",\"done\":" + std::to_string(p.done) + ",\"sent\":" + std::to_string(p.sent) +
		       ",\"speed\":" + std::to_string(task.speed) + ",\"peers\":" + std::to_string(p.peers) + ",\"error\":" + json_text(p.error) + "}";
	}
	return out + "]}\n";
}

std::string Manager::command(std::string_view line, std::string_view data) {
	const auto space = line.find(' ');
	const auto verb = line.substr(0, space);
	const auto argument = space == std::string_view::npos ? std::string_view{} : line.substr(space + 1);
	if (verb == "list") return list();
	if (verb == "add") return add(std::string{argument}, {});
	if (verb == "add-torrent") return data.empty() || data.size() > kTorrent ? "error not a torrent file\n" : add({}, data);

	unsigned id{0};
	if (std::from_chars(argument.data(), argument.data() + argument.size(), id).ec != std::errc{}) return "error which one?\n";
	const auto task = std::ranges::find(tasks_, id, &Task::id);
	if (task == tasks_.end()) return "error there is no such download\n";
	if (verb == "pause") {
		if (task->state != Task::State::active && task->state != Task::State::queued) return "error it does not run\n";
		halt(*task);
		task->state = Task::State::paused;
	} else if (verb == "resume") {
		if (task->state != Task::State::paused && task->state != Task::State::failed) return "error it is not paused\n";
		task->state = Task::State::queued;
		task->progress.error.clear();
	} else if (verb == "remove") {
		// Finished files stay, and what there is of a torrent too.
		halt(*task);
		if (task->source.empty()) unlink(torrent_file(*task).c_str());
		if (!task->source.empty() && !is_magnet(task->source) && task->state != Task::State::done) unlink((directory() + "/" + task->name + ".part").c_str());
		tasks_.erase(task);
	} else {
		return "error unknown command\n";
	}
	save();
	return "ok\n";
}

}  // namespace downloads

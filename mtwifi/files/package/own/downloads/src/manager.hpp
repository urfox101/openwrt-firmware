#pragma once
// The queue: what there is to download, and the processes that do it.

#include <sys/types.h>

#include <string>
#include <string_view>
#include <vector>

#include "bt.hpp"
#include "system.hpp"

namespace downloads {

struct Settings {
	std::string mount;         // the disk
	std::string state;         // the directory for the queue
	unsigned active{2};        // at the same time
	unsigned uid{1000};        // of the processes that download
	unsigned gid{1000};
	Limits limits;
};

struct Task {
	enum class State : std::uint8_t { queued, active, paused, done, failed };
	unsigned id{0};
	State state{State::queued};
	std::string source;  // an address, a magnet link, or empty: the torrent file is in the state directory
	std::string name;
	Progress progress;
	pid_t process{-1};
	Fd output;
	std::string text;
	std::uint64_t speed{0};
	std::int64_t measured{0};
};

class Manager {
public:
	explicit Manager(Settings settings) : settings_{std::move(settings)} {}
	~Manager() { stop_all(); }
	Manager(const Manager&) = delete;
	Manager& operator=(const Manager&) = delete;

	void load();
	// Starts what can be started and collects what has ended.
	void work();
	// The answer begins with "ok" or "error".
	[[nodiscard]] std::string command(std::string_view line, std::string_view data);
	[[nodiscard]] std::vector<int> outputs() const;
	void stop_all();

private:
	[[nodiscard]] std::string directory() const { return settings_.mount + "/Downloads"; }
	[[nodiscard]] std::string torrent_file(const Task& task) const { return settings_.state + "/" + std::to_string(task.id) + ".torrent"; }
	[[nodiscard]] bool ready();
	[[nodiscard]] std::string add(std::string source, std::string_view torrent);
	[[nodiscard]] std::string list() const;
	[[nodiscard]] std::string free_name(const std::string& name) const;
	void start(Task& task);
	void read(Task& task);
	void finish(Task& task, int status);
	void halt(Task& task);
	void save() const;

	Settings settings_;
	std::vector<Task> tasks_;
	unsigned last_{0};
	std::string problem_;
};

}  // namespace downloads

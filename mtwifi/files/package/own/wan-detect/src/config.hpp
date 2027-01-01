#pragma once
// The configuration of the router, read and written with the `uci` program.

#include "uci.hpp"

namespace wandetect {

class Config {
public:
	// Another directory is for tests.
	explicit Config(std::string directory) : directory_{std::move(directory)} {}

	// Committed settings only. nullopt when there is no such file or it cannot be read.
	[[nodiscard]] std::optional<UciPackage> read(const std::string& package) const { return read(package, "/var/run/wan-detect/none"); }

	// Whether the watcher may move the WAN: as the router mode says, where there is one
	// (EA0326GMP), and elsewhere as /etc/config/wan-detect says.
	[[nodiscard]] bool automatic() const;

	struct Outcome {
		std::string error;
		bool changed{false};
		bool has_wan{false};
	};
	// Makes the jack the WAN port, all or nothing for each of the two files.
	Outcome assign(std::string_view jack);

private:
	[[nodiscard]] std::optional<UciPackage> read(const std::string& package, const std::string& changes) const;
	// Puts the edits into a directory of our own, so that no pending changes of others get committed.
	[[nodiscard]] bool stage(const std::string& package, const UciPackage& before, const std::vector<UciEdit>& edits, const std::string& changes) const;
	[[nodiscard]] bool commit(const std::string& package, const std::string& changes) const;

	std::string directory_;
};

// Applies the new settings to the running system.
bool reload_network();

}  // namespace wandetect

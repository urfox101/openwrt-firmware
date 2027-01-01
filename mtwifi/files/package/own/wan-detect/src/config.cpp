#include "config.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdlib>

#include "links.hpp"
#include "process.hpp"
#include "runtime.hpp"
#include "unique_fd.hpp"

namespace wandetect {
namespace {

class TemporaryDirectory {
public:
	TemporaryDirectory() {
		std::string name{std::string{kRunDirectory} + "/uci.XXXXXX"};
		if (::mkdtemp(name.data()) != nullptr) path_ = name;
	}
	~TemporaryDirectory() {
		if (path_.empty()) return;
		for (const char* const file : {"/network", "/system"}) ::unlink((path_ + file).c_str());
		::rmdir(path_.c_str());
	}
	TemporaryDirectory(const TemporaryDirectory&) = delete;
	TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
	[[nodiscard]] const std::string& path() const { return path_; }

private:
	std::string path_;
};

// uci lists the anonymous sections in the same order, so the packages compare as they are.
bool same(const UciPackage& a, const UciPackage& b) { return a == b; }

}  // namespace

std::optional<UciPackage> Config::read(const std::string& package, const std::string& changes) const {
	const auto result = run_process({"uci", "-c", directory_, "-t", changes, "show", package});
	if (!result.ok()) return std::nullopt;
	return parse_uci_show(result.output, package);
}

bool Config::stage(const std::string& package, const UciPackage& before, const std::vector<UciEdit>& edits, const std::string& changes) const {
	if (!run_process({"uci", "-c", directory_, "-t", changes, "batch"}, batch_text(package, edits)).ok()) return false;
	const auto after = read(package, changes);
	return after && same(*after, apply(before, edits));
}

bool Config::commit(const std::string& package, const std::string& changes) const {
	return run_process({"uci", "-c", directory_, "-t", changes, "commit", package}).ok();
}

Config::Outcome Config::assign(std::string_view jack) {
	Outcome outcome;
	const auto failed = [&](std::string reason) {
		outcome.error = std::move(reason);
		return outcome;
	};
	if (!make_run_directory()) return failed("cannot write to /var/run");
	const UniqueFd lock{::open((std::string{kRunDirectory} + "/assign.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600)};
	if (!lock || ::flock(lock.get(), LOCK_EX) != 0) return failed("cannot lock");

	const auto network = read("network");
	if (!network) return failed("cannot read the network settings");
	const auto system = read("system");
	std::vector<std::string> present;
	for (auto& one : read_jacks()) present.push_back(std::move(one.name));
	const AssignPlan plan{plan_assign(*network, system.value_or(UciPackage{}), jack, present)};
	outcome.has_wan = plan.has_wan;
	if (!plan.error.empty()) return failed(plan.error);
	if (plan.empty()) return outcome;

	const TemporaryDirectory changes;
	if (changes.path().empty()) return failed("cannot write to /var/run");
	// Both are checked before the first of them is written.
	if (!plan.network.empty() && !stage("network", *network, plan.network, changes.path())) return failed("uci did not take the network settings");
	if (!plan.system.empty() && !stage("system", *system, plan.system, changes.path())) return failed("uci did not take the LED settings");
	if (!plan.network.empty() && !commit("network", changes.path())) return failed("cannot save the network settings");
	outcome.changed = true;
	if (!plan.system.empty() && !commit("system", changes.path())) return failed("cannot save the LED settings");
	return outcome;
}

bool Config::automatic() const {
	if (const auto mode = read("routermode")) {
		if (const auto* const main = find_section(*mode, "main")) return main->get("mode") == "router" && main->get("auto_wan") != "0";
	}
	const auto own = read("wan-detect");
	const auto* const main = own ? find_section(*own, "main") : nullptr;
	return main != nullptr && main->get("enabled") == "1";
}

bool reload_network() {
	const bool network{run_process({"/etc/init.d/network", "reload"}, {}, std::chrono::seconds{40}).ok()};
	// Flush MediaTek HNAT PPE entries if HNAT is active so flows re-learn the moved WAN jack.
	const auto write_toggle = [](const char* val) {
		if (const UniqueFd fd{::open("/sys/kernel/debug/hnat/hook_toggle", O_WRONLY | O_CLOEXEC)}; fd) {
			return ::write(fd.get(), val, 1) == 1;
		}
		return false;
	};
	if (const UniqueFd toggle{::open("/sys/kernel/debug/hnat/hook_toggle", O_RDONLY | O_CLOEXEC)}; toggle) {
		char current{'0'};
		if (::read(toggle.get(), &current, 1) == 1 && current == '1') {
			if (write_toggle("0") && !write_toggle("1")) (void)write_toggle("1");
		}
	}
	const bool led{run_process({"/etc/init.d/led", "restart"}, {}, std::chrono::seconds{20}).ok()};
	return network && led;
}

}  // namespace wandetect

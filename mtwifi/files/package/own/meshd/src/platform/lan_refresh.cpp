#include "platform/lan_refresh.hpp"

#include <array>
#include <charconv>

namespace mesh::platform {
namespace {

constexpr std::chrono::seconds kReadyLimit{35};  // twice the longest usual delay of a bridge port, and some
constexpr std::chrono::seconds kProgramLimit{10};

// The next field of a line, separated by white space.
std::string_view field(std::string_view& line) {
	const auto start = line.find_first_not_of(" \t");
	if (start == std::string_view::npos) return {};
	line.remove_prefix(start);
	const auto result = line.substr(0, line.find_first_of(" \t"));
	line.remove_prefix(result.size());
	return result;
}

}  // namespace

std::string default_gateway(std::string_view routes, std::string_view interface) {
	while (!routes.empty()) {
		auto line = routes.substr(0, routes.find('\n'));
		routes.remove_prefix(line.size() == routes.size() ? line.size() : line.size() + 1);
		if (field(line) != interface || field(line) != "00000000") continue;
		const auto gateway = field(line);
		std::uint32_t value{0};
		const auto [rest, error] = std::from_chars(gateway.data(), gateway.data() + gateway.size(), value, 16);
		if (gateway.size() != 8 || error != std::errc{} || rest != gateway.data() + gateway.size() || value == 0) continue;
		// The number is the address as a little-endian processor reads it.
		std::string text;
		for (int i{0}; i < 4; ++i, value >>= 8U) text += (i > 0 ? "." : "") + std::to_string(value & 0xFFU);
		return text;
	}
	return {};
}

void LanRefresh::request(Time now) {
	step_ = Step::waiting;
	since_ = now;
}

void LanRefresh::begin(Step step, Time now, const std::vector<std::string>& program) {
	step_ = system_.start(program) ? step : Step::idle;
	since_ = now;
}

void LanRefresh::tick(Time now, bool ready) {
	if (step_ == Step::idle) return;
	if (step_ == Step::waiting) {
		if (ready) {
			const auto address = system_.lan().address;
			if (address.empty()) {
				renew(now);
			} else {
				begin(Step::announcing, now, {"arping", "-U", "-q", "-c", "2", "-I", "br-lan", "-s", address, address});
				if (step_ == Step::idle) ask(now);
			}
		} else if (now - since_ >= kReadyLimit) {
			step_ = Step::idle;
		}
		return;
	}
	const auto status = system_.poll();
	const bool late{now - since_ >= kProgramLimit};
	if (!status && !late) return;
	if (late && system_.stop) system_.stop();
	if (step_ == Step::announcing) {
		ask(now);
	} else if (step_ == Step::asking && status != 0) {
		renew(now);
	} else {
		if (system_.stop) system_.stop();
		step_ = Step::idle;
	}
}

// Renewing drops the old address first even if it was still good, so only when needed.
void LanRefresh::ask(Time now) {
	const auto gateway = system_.lan().gateway;
	if (gateway.empty()) {
		renew(now);
	} else {
		begin(Step::asking, now, {"ping", "-q", "-c", "3", "-W", "1", gateway});
	}
}

void LanRefresh::renew(Time now) {
	log(LogLevel::info, "目前的位址連不到閘道，重新取得位址");
	begin(Step::renewing, now, {"ubus", "call", "network.interface.lan", "renew"});
}

}  // namespace mesh::platform

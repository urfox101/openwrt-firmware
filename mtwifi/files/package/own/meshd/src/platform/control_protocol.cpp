#include "platform/control_protocol.hpp"

#include <array>
#include <charconv>
#include <limits>

#include "platform/json.hpp"

namespace mesh::platform {
namespace {

struct Name {
	std::string_view text;
	Request::Command command;
};
constexpr std::array<Name, 7> kCommands{{
    {"status", Request::Command::status},
    {"approve", Request::Command::approve},
    {"remove", Request::Command::remove},
    {"steering", Request::Command::steering},
    {"join", Request::Command::join},
    {"forget-controller", Request::Command::forget_controller},
    {"restore", Request::Command::restore},
}};

const Name* find_command(std::string_view text) {
	for (const auto& name : kCommands) {
		if (name.text == text) return &name;
	}
	return nullptr;
}

bool takes_mac(Request::Command command) {
	return command == Request::Command::approve || command == Request::Command::remove || command == Request::Command::join;
}

bool read(const JsonValue& value, std::optional<bool>& out) {
	const auto* flag = std::get_if<bool>(&value);
	if (flag != nullptr) out = *flag;
	return flag != nullptr;
}

bool read(const JsonValue& value, std::optional<int>& out) {
	const auto* number = std::get_if<std::int64_t>(&value);
	if (number == nullptr || *number < -100000 || *number > 100000) return false;
	out = static_cast<int>(*number);
	return true;
}

bool read(const JsonValue& value, std::optional<std::chrono::seconds>& out) {
	std::optional<int> number;
	if (!read(value, number)) return false;
	out = std::chrono::seconds{*number};
	return true;
}

bool read_steering(std::string_view name, const JsonValue& value, SteeringPatch& patch) {
	if (name == "enabled") return read(value, patch.enabled);
	if (name == "dry_run") return read(value, patch.dry_run);
	if (name == "band_steering") return read(value, patch.bands);
	if (name == "weak_dbm") return read(value, patch.weak_dbm);
	if (name == "better_by_db") return read(value, patch.better_by_db);
	if (name == "weak_for") return read(value, patch.weak_for);
	if (name == "quiet_time") return read(value, patch.quiet_time);
	return false;
}

}  // namespace

SteeringSettings SteeringPatch::applied_to(SteeringSettings settings) const {
	settings.enabled = enabled.value_or(settings.enabled);
	settings.dry_run = dry_run.value_or(settings.dry_run);
	settings.bands = bands.value_or(settings.bands);
	settings.weak_dbm = weak_dbm.value_or(settings.weak_dbm);
	settings.better_by_db = better_by_db.value_or(settings.better_by_db);
	settings.weak_for = weak_for.value_or(settings.weak_for);
	settings.quiet_time = quiet_time.value_or(settings.quiet_time);
	return settings;
}

bool steering_in_range(const SteeringSettings& s) {
	using std::chrono::seconds;
	return s.weak_dbm >= -95 && s.weak_dbm <= -40 && s.better_by_db >= 3 && s.better_by_db <= 40 && s.weak_for >= seconds{5} && s.weak_for <= seconds{600} &&
	       s.quiet_time >= seconds{60} && s.quiet_time <= seconds{4800};
}

std::optional<MacAddr> parse_device_mac(std::string_view text) {
	const auto mac = MacAddr::parse(text);
	if (!mac || mac->is_zero() || mac->is_multicast()) return std::nullopt;
	return mac;
}

std::optional<Request> parse_request(std::string_view line) {
	if (line.size() > kMaxRequest) return std::nullopt;
	const auto fields = parse_flat_json(line);
	if (!fields) return std::nullopt;
	const auto command = fields->find("cmd");
	if (command == fields->end()) return std::nullopt;
	const auto* name = std::get_if<std::string>(&command->second);
	const auto* known = name == nullptr ? nullptr : find_command(*name);
	if (known == nullptr) return std::nullopt;

	Request request{known->command, {}, {}};
	bool has_mac{false};
	for (const auto& [key, value] : *fields) {
		if (key == "cmd") continue;
		if (key == "mac" && takes_mac(request.command)) {
			const auto* text = std::get_if<std::string>(&value);
			const auto mac = text == nullptr ? std::nullopt : parse_device_mac(*text);
			if (!mac) return std::nullopt;
			request.mac = *mac;
			has_mac = true;
		} else if (request.command != Request::Command::steering || !read_steering(key, value, request.steering)) {
			return std::nullopt;
		}
	}
	if (takes_mac(request.command) && !has_mac) return std::nullopt;
	return request;
}

std::optional<std::string> request_from_arguments(std::span<const std::string_view> arguments) {
	if (arguments.empty()) return std::nullopt;
	const auto* known = find_command(arguments[0]);
	if (known == nullptr) return std::nullopt;
	JsonWriter json;
	json.begin_object().field("cmd", arguments[0]);
	auto rest = arguments.subspan(1);
	if (takes_mac(known->command)) {
		if (rest.size() != 1 || !parse_device_mac(rest[0])) return std::nullopt;
		json.field("mac", rest[0]);
	} else if (known->command == Request::Command::steering) {
		if (rest.empty()) return std::nullopt;
		if (rest[0] == "off" || rest[0] == "on" || rest[0] == "dry-run") {
			json.field("enabled", rest[0] != "off");
			if (rest[0] != "off") json.field("dry_run", rest[0] == "dry-run");
			rest = rest.subspan(1);
		}
		for (const auto argument : rest) {
			const auto equals = argument.find('=');
			if (equals == std::string_view::npos) return std::nullopt;
			const auto key = argument.substr(0, equals);
			const auto value = argument.substr(equals + 1);
			if (key == "band_steering") {
				if (value != "0" && value != "1") return std::nullopt;
				json.field(key, value == "1");
				continue;
			}
			if (key != "weak_dbm" && key != "better_by_db" && key != "weak_for" && key != "quiet_time") return std::nullopt;
			int number{0};
			const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
			if (error != std::errc{} || end != value.data() + value.size()) return std::nullopt;
			json.field(key, number);
		}
	} else if (!rest.empty()) {
		return std::nullopt;
	}
	json.end_object();
	return json.take();
}

std::string ok_reply() { return R"({"ok":true})"; }

std::string error_reply(std::string_view message) {
	JsonWriter json;
	json.begin_object().field("ok", false).field("error", message).end_object();
	return json.take();
}

bool reply_ok(std::string_view reply) { return reply.starts_with(R"({"ok":true)"); }

}  // namespace mesh::platform

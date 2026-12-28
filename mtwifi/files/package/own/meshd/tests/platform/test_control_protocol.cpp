#include <gtest/gtest.h>

#include "platform/control_protocol.hpp"

using namespace mesh;
using namespace mesh::platform;
using namespace std::chrono_literals;

namespace {
std::optional<Request> through(std::vector<std::string_view> arguments) {
	const auto line = request_from_arguments(arguments);
	return line ? parse_request(*line) : std::nullopt;
}
}  // namespace

TEST(ControlProtocol, ArgumentsBecomeRequests) {
	EXPECT_EQ(through({"status"})->command, Request::Command::status);
	EXPECT_EQ(through({"forget-controller"})->command, Request::Command::forget_controller);
	EXPECT_EQ(through({"restore"})->command, Request::Command::restore);
	const auto approve = through({"approve", "02:11:22:33:44:55"});
	ASSERT_TRUE(approve);
	EXPECT_EQ(approve->command, Request::Command::approve);
	EXPECT_EQ(approve->mac.str(), "02:11:22:33:44:55");
	EXPECT_EQ(through({"remove", "02:11:22:33:44:55"})->command, Request::Command::remove);
	const auto join = through({"join", "02:11:22:33:44:55"});
	ASSERT_TRUE(join);
	EXPECT_EQ(join->command, Request::Command::join);
	EXPECT_EQ(join->mac.str(), "02:11:22:33:44:55");
	EXPECT_FALSE(through({"join"}));
}

TEST(ControlProtocol, Steering) {
	const auto request = through({"steering", "dry-run", "weak_dbm=-75", "better_by_db=12", "weak_for=30", "quiet_time=600"});
	ASSERT_TRUE(request);
	const auto settings = request->steering.applied_to({});
	EXPECT_TRUE(settings.enabled);
	EXPECT_TRUE(settings.dry_run);
	EXPECT_EQ(settings.weak_dbm, -75);
	EXPECT_EQ(settings.better_by_db, 12);
	EXPECT_EQ(settings.weak_for, 30s);
	EXPECT_EQ(settings.quiet_time, 600s);

	EXPECT_FALSE(settings.bands);
	const auto bands = through({"steering", "band_steering=1"});
	ASSERT_TRUE(bands);
	EXPECT_TRUE(bands->steering.applied_to({}).bands);
	EXPECT_FALSE(bands->steering.applied_to({}).enabled);
	EXPECT_FALSE(through({"steering", "band_steering=2"}));

	SteeringSettings before;
	before.dry_run = false;
	const auto off = through({"steering", "off"})->steering.applied_to(before);
	EXPECT_FALSE(off.enabled);
	EXPECT_FALSE(off.dry_run) << "off must not touch the other settings";
	EXPECT_FALSE(through({"steering", "on"})->steering.applied_to({}).dry_run);
}

TEST(ControlProtocol, SteeringRange) {
	SteeringSettings s;
	EXPECT_TRUE(steering_in_range(s));
	s.weak_dbm = -20;
	EXPECT_FALSE(steering_in_range(s));
	s = {};
	s.quiet_time = 0s;
	EXPECT_FALSE(steering_in_range(s));
	s = {};
	s.better_by_db = 0;
	EXPECT_FALSE(steering_in_range(s));
}

TEST(ControlProtocol, RefusesBadArguments) {
	EXPECT_FALSE(through({}));
	EXPECT_FALSE(through({"reboot"}));
	EXPECT_FALSE(through({"status", "now"}));
	EXPECT_FALSE(through({"approve"}));
	EXPECT_FALSE(through({"approve", "x"}));
	EXPECT_FALSE(through({"approve", "00:00:00:00:00:00"}));
	EXPECT_FALSE(through({"approve", "ff:ff:ff:ff:ff:ff"}));
	EXPECT_FALSE(through({"steering"}));
	EXPECT_FALSE(through({"steering", "maybe"}));
	EXPECT_FALSE(through({"steering", "weak_dbm=-7x"}));
	EXPECT_FALSE(through({"steering", "weak_dbm="}));
	EXPECT_FALSE(through({"steering", "other=1"}));
}

TEST(ControlProtocol, RefusesBadRequests) {
	for (const std::string line :
	     {"", "{}", "status", R"({"cmd":1})", R"({"cmd":"approve"})", R"({"cmd":"approve","mac":7})", R"({"cmd":"status","mac":"02:11:22:33:44:55"})",
	      R"({"cmd":"steering","weak_dbm":"x"})", R"({"cmd":"steering","enabled":1})", R"({"cmd":"steering","weak_dbm":9999999999})"}) {
		EXPECT_FALSE(parse_request(line)) << line;
	}
	EXPECT_FALSE(parse_request(R"({"cmd":"status"})" + std::string(kMaxRequest, ' ')));
}

TEST(ControlProtocol, Replies) {
	EXPECT_TRUE(reply_ok(ok_reply()));
	EXPECT_FALSE(reply_ok(error_reply("x\"y")));
	EXPECT_EQ(error_reply("x\"y"), R"({"ok":false,"error":"x\"y"})");
}

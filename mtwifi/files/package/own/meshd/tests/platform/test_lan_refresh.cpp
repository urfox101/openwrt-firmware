#include <gtest/gtest.h>

#include "platform/lan_refresh.hpp"

using namespace mesh;
using namespace mesh::platform;
using namespace std::chrono_literals;

namespace {

struct LanRefreshTest : testing::Test {
	LanAddress lan{"192.0.2.5", "192.0.2.1"};
	std::vector<std::string> programs;
	std::vector<std::string> last;
	std::optional<int> result{0};
	bool starts{true};
	LanRefresh refresh{{[this] { return lan; },
	                    [this](const std::vector<std::string>& program) {
		                    last = program;
		                    if (starts) programs.push_back(program[0]);
		                    return starts;
	                    },
	                    [this] { return result; }}};
	Time now{};
	void run(std::chrono::milliseconds time, bool ready = true) {
		for (const auto end = now + time; now < end; now += 200ms) refresh.tick(now, ready);
	}
};
using Programs = std::vector<std::string>;

}  // namespace

TEST_F(LanRefreshTest, GoodAddressIsKept) {
	run(1s);
	EXPECT_TRUE(programs.empty()) << "nobody asked";
	refresh.request(now);
	run(1s, false);
	EXPECT_TRUE(programs.empty()) << "the port does not pass frames yet";
	run(200ms);
	EXPECT_EQ(last, (Programs{"arping", "-U", "-q", "-c", "2", "-I", "br-lan", "-s", "192.0.2.5", "192.0.2.5"}));
	run(2s);
	EXPECT_EQ(programs, (Programs{"arping", "ping"}));
	EXPECT_EQ(last.back(), "192.0.2.1");
	EXPECT_TRUE(refresh.idle());
}

TEST_F(LanRefreshTest, RenewsWithoutAnAnswer) {
	result = 1;
	refresh.request(now);
	run(2s);
	EXPECT_EQ(programs, (Programs{"arping", "ping", "ubus"}));
	EXPECT_EQ(last, (Programs{"ubus", "call", "network.interface.lan", "renew"}));
	EXPECT_TRUE(refresh.idle());
}

TEST_F(LanRefreshTest, RenewsWithoutAddressOrGateway) {
	lan = {};
	refresh.request(now);
	run(2s);
	EXPECT_EQ(programs, Programs{"ubus"});
	programs.clear();
	lan.address = "192.0.2.5";
	refresh.request(now);
	run(2s);
	EXPECT_EQ(programs, (Programs{"arping", "ubus"}));
}

TEST_F(LanRefreshTest, HangingAndMissingProgramsEnd) {
	result.reset();
	refresh.request(now);
	run(40s);
	EXPECT_EQ(programs, (Programs{"arping", "ping", "ubus"}));
	EXPECT_TRUE(refresh.idle());
	starts = false;
	refresh.request(now);
	run(1s);
	EXPECT_TRUE(refresh.idle());
}

TEST_F(LanRefreshTest, GivesUpAndCancels) {
	refresh.request(now);
	run(40s, false);
	EXPECT_TRUE(refresh.idle());
	refresh.request(now);
	refresh.cancel();
	run(1s);
	EXPECT_TRUE(programs.empty());
}

TEST(DefaultGateway, FromTheRoutingTable) {
	const std::string head{"Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\n"};
	EXPECT_EQ(default_gateway(head + "eth9\t00000000\t010000C0\t0003\n" + "br-lan\t000200C0\t00000000\t0001\nbr-lan\t00000000\t010200C0\t0003\t0\n", "br-lan"),
	          "192.0.2.1");
	EXPECT_EQ(default_gateway(head, "br-lan"), "");
	EXPECT_EQ(default_gateway("br-lan\t00000000\t00000000\n", "br-lan"), "");
	EXPECT_EQ(default_gateway("br-lan\t00000000\tzz\nbr-lan\t00000000", "br-lan"), "");
	EXPECT_EQ(default_gateway("", "br-lan"), "");
}

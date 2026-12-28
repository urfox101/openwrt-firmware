// Needs a Linux machine; the access point itself is not needed.
#include <gtest/gtest.h>

#include "mesh/mtwifi.hpp"

namespace mesh {
namespace {

TEST(LinuxSystem, StartsWithoutAnyWifi) {
	WifiDriverOptions options;
	options.wireless_config = "/nonexistent/wireless";
	options.previous_config = "/nonexistent/previous";
	options.uci_changes = "/nonexistent/uci";
	options.profiles = {"/nonexistent/profile"};
	options.boot_map_mode = "/nonexistent/mode";
	options.bridge = "meshd-test-none";
	const auto driver = make_wifi_driver(options);
	ASSERT_NE(driver, nullptr);
	EXPECT_GE(driver->descriptor(), 0);
	const Time now{std::chrono::seconds{1000}};
	driver->tick(now);
	driver->dispatch(now);
	EXPECT_TRUE(driver->needs_restart());
	EXPECT_TRUE(driver->radio().radios().empty());
	EXPECT_FALSE(driver->uplink().associated());
	EXPECT_FALSE(driver->restore_previous());
}

}  // namespace
}  // namespace mesh

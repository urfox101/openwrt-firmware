#include <gtest/gtest.h>

#include "json.hpp"

namespace wandetect {
namespace {

TEST(Json, QuotesAnything) {
	EXPECT_EQ(json_quote("a\"b\\c\n\x7F"), "\"a\\\"b\\\\c\\u000a\\u007f\"");
	EXPECT_EQ(json_quote("\xC3\xA9"), "\"??\"");
}

TEST(Json, ReadsTheTopLevelOnly) {
	const auto fields = json_scalars(R"({ "up": true, "l3_device": "eth1", "ipv4-address": [ { "up": false, "x": "]}" } ],
		"data": { "up": false }, "uptime": 12, "autostart": true })");
	ASSERT_TRUE(fields);
	EXPECT_EQ(fields->at("up"), "true");
	EXPECT_EQ(fields->at("l3_device"), "eth1");
	EXPECT_EQ(fields->at("uptime"), "12");
	EXPECT_EQ(fields->size(), 4U);
}

TEST(Json, RejectsWhatIsNoObject) {
	for (const char* const text : {"", "[", "{", "{\"a\"", "{\"a\":", "{\"a\":1", "{\"a\":[", "{\"a\":\"", "{\"a\":\"\\", "{a:1}", "{\"a\":}"})
		EXPECT_FALSE(json_scalars(text)) << text;
	EXPECT_TRUE(json_scalars("{}"));
}

}  // namespace
}  // namespace wandetect

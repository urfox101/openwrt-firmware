#include <gtest/gtest.h>

#include "platform/json.hpp"

using namespace mesh::platform;

TEST(Json, EscapesAnyOctets) {
	EXPECT_EQ(json_quote("a\"b\\c"), R"("a\"b\\c")");
	EXPECT_EQ(json_quote(std::string_view{"\0\n\x1f\x7f", 4}), R"("\u0000\u000a\u001f\u007f")");
	EXPECT_EQ(json_quote("\xE5\xAE\xB6 \xF0\x9F\x8F\xA0"), "\"\xE5\xAE\xB6 \xF0\x9F\x8F\xA0\"");
}

TEST(Json, ReplacesInvalidUtf8) {
	const std::string r{"\xEF\xBF\xBD"};
	EXPECT_EQ(json_quote("\xFF"), "\"" + r + "\"");
	EXPECT_EQ(json_quote("\xE5\xAE"), "\"" + r + r + "\"");                  // cut short
	EXPECT_EQ(json_quote("\xC0\xAF"), "\"" + r + r + "\"");                  // overlong
	EXPECT_EQ(json_quote("\xED\xA0\x80"), "\"" + r + r + r + "\"");          // surrogate
	EXPECT_EQ(json_quote("\xF4\x90\x80\x80"), "\"" + r + r + r + r + "\"");  // above U+10FFFF
	EXPECT_EQ(json_quote("\xE5\"x"), "\"" + r + "\\\"x\"");                  // must not swallow the quote
}

TEST(Json, WritesNestedValues) {
	JsonWriter json;
	json.begin_object().field("a", 1).field("b", "x").key("c").begin_array().number(-2).boolean(true).null();
	json.begin_object().end_object().begin_array().end_array().end_array().field("d", false).end_object();
	EXPECT_EQ(json.take(), R"({"a":1,"b":"x","c":[-2,true,null,{},[]],"d":false})");
}

TEST(Json, ReadsFlatObjects) {
	const auto fields = parse_flat_json(" { \"a\" : \"x\\n\\u5bb6\\/\", \"b\":-12 ,\"c\":true,\"d\":false } \n");
	ASSERT_TRUE(fields);
	EXPECT_EQ(std::get<std::string>(fields->at("a")), "x\n\xE5\xAE\xB6/");
	EXPECT_EQ(std::get<std::int64_t>(fields->at("b")), -12);
	EXPECT_TRUE(std::get<bool>(fields->at("c")));
	EXPECT_FALSE(std::get<bool>(fields->at("d")));
	EXPECT_TRUE(parse_flat_json("{}"));
}

TEST(Json, RefusesEverythingElse) {
	for (const std::string text : {"",
	                               "{",
	                               "[]",
	                               "{\"a\"}",
	                               "{\"a\":}",
	                               "{\"a\":1,}",
	                               "{\"a\":1}x",
	                               "{\"a\":1,\"a\":2}",
	                               "{\"a\":{}}",
	                               "{\"a\":[1]}",
	                               "{\"a\":null}",
	                               "{\"a\":1.5}",
	                               "{\"a\":99999999999999999999}",
	                               "{\"a\":\"\\ud800\"}",
	                               "{\"a\":\"\\u12\"}",
	                               "{\"a\":\"\\x\"}",
	                               "{\"a\":\"\xFF\"}",
	                               "{\"a\":\"x\ny\"}",
	                               "{a:1}",
	                               "{\"a\":\"\\"}) {
		EXPECT_FALSE(parse_flat_json(text)) << text;
	}
	std::string many{"{"};
	for (int i{0}; i < 17; ++i) many += (i > 0 ? ",\"" : "\"") + std::to_string(i) + "\":1";
	EXPECT_FALSE(parse_flat_json(many + "}"));
}

TEST(Json, WhatIsWrittenCanBeRead) {
	std::string all;
	for (int c{0}; c < 128; ++c) all.push_back(static_cast<char>(c));
	const auto fields = parse_flat_json("{\"a\":" + json_quote(all) + "}");
	ASSERT_TRUE(fields);
	EXPECT_EQ(std::get<std::string>(fields->at("a")), all);
}

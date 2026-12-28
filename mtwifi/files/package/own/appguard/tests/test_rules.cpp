#include "rules.hpp"
#include "usage.hpp"

#include <gtest/gtest.h>

using namespace appguard;

static const char *const text = "# apps\napp facebook facebook.com fbcdn.net\napp messenger messenger.com edge-chat.facebook.com\napp line line.me\n"
                                "person 1 messenger\nsite 1 bad.example\nperson 2\nperson 3 facebook line\n";

TEST(Rules, Judge) {
	Rules r;
	ASSERT_TRUE(r.load(text));
	EXPECT_EQ(r.persons(), (std::vector<unsigned>{1, 2, 3}));
	EXPECT_TRUE(r.judge(1, "edge-chat.facebook.com").block);
	EXPECT_EQ(r.judge(1, "edge-chat.facebook.com").app, "messenger");
	EXPECT_FALSE(r.judge(1, "www.facebook.com").block);
	EXPECT_EQ(r.judge(1, "www.facebook.com").app, "facebook");
	EXPECT_TRUE(r.judge(3, "edge-chat.facebook.com").block); // all of Facebook
	EXPECT_EQ(r.judge(3, "edge-chat.facebook.com").app, "facebook");
	EXPECT_TRUE(r.judge(3, "line.me").block);
	EXPECT_FALSE(r.judge(3, "online.me").block);
	EXPECT_EQ(r.judge(3, "online.me").app, "");
	EXPECT_TRUE(r.judge(1, "x.bad.example").block);
	EXPECT_FALSE(r.judge(2, "line.me").block);
	EXPECT_FALSE(r.judge(9, "line.me").block);
}

TEST(Rules, BadLines) {
	Rules r;
	EXPECT_EQ(r.load("app line line.me\nperson x line\n").error(), 2u);
	EXPECT_EQ(r.load("person 0 line").error(), 1u);
	EXPECT_EQ(r.load("hello 1").error(), 1u);
	EXPECT_EQ(r.load("person").error(), 1u);
	EXPECT_TRUE(r.load(""));
}

TEST(Usage, LastDayOnly) {
	Usage u;
	u.add(1, {false, "line"}, 100);
	u.add(1, {true, "tiktok"}, 200);
	u.add(1, {true, ""}, 200);
	EXPECT_EQ(u.json(200), "{\"1\":{\"line\":{\"count\":1,\"blocked\":0,\"last\":100},\"tiktok\":{\"count\":0,\"blocked\":1,\"last\":200}}}\n");
	EXPECT_FALSE(u.changed());
	EXPECT_EQ(u.json(100 + Usage::keep + 1), "{\"1\":{\"tiktok\":{\"count\":0,\"blocked\":1,\"last\":200}}}\n");
}

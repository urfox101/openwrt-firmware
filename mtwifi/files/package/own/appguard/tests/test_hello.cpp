#include "bytes.hpp"

#include <gtest/gtest.h>

using namespace appguard;

static Data text(std::string_view s) { return {s.begin(), s.end()}; }

TEST(Hello, NameOfTls) {
	const Target t = read_target(records(hello("GW.Line.naver.jp")));
	EXPECT_EQ(t.status, Status::found);
	EXPECT_EQ(t.name, "gw.line.naver.jp");
}

TEST(Hello, SeveralRecords) { EXPECT_EQ(read_target(records(hello("www.facebook.com", 1500), 100)).name, "www.facebook.com"); }

TEST(Hello, EveryPrefixAsksForMoreUntilTheNameIsThere) {
	for (const Data &whole : {records(hello("line.me", 300)), records(hello("line.me", 300), 64)}) {
		bool found = false;
		for (std::size_t n = 0; n <= whole.size(); ++n) {
			const Target t = read_target(Bytes(whole).first(n));
			ASSERT_NE(t.status, Status::unknown) << n;
			ASSERT_FALSE(found && t.status != Status::found) << n;
			found = t.status == Status::found;
			if (found) {
				ASSERT_EQ(t.name, "line.me");
			}
		}
		EXPECT_TRUE(found);
	}
}

TEST(Hello, WithoutNameOrNonsense) {
	EXPECT_EQ(read_target(records(hello(""))).status, Status::unknown);
	EXPECT_EQ(read_target(records(hello("a b"))).status, Status::unknown);
	EXPECT_EQ(read_target(records(hello(std::string(300, 'a')))).status, Status::unknown);
	EXPECT_EQ(read_target(records({2, 0, 0, 1, 0})).status, Status::unknown);
	EXPECT_EQ(read_target(text("SSH-2.0-x")).status, Status::unknown);
	EXPECT_EQ(read_target(Data{0x17, 3, 3, 0, 1, 0}).status, Status::unknown);
}

// Run with the sanitizers: whatever arrives, nothing is read outside of it.
TEST(Hello, DamagedBytes) {
	const Data good = records(hello("line.me", 40), 50);
	for (std::size_t i = 0; i < good.size(); ++i)
		for (const int v : {0, 1, 0x7f, 0xff}) {
			Data bad = good;
			bad[i] = static_cast<std::uint8_t>(v);
			(void)read_target(bad);
			(void)read_segment(packet4(tcp(1, 0x18, bad)));
		}
	const Data p = packet4(tcp(1, 0x18, good));
	for (std::size_t n = 0; n < p.size(); ++n)
		EXPECT_FALSE(read_segment(Bytes(p).first(n)));
	for (std::size_t i = 0; i < 44; ++i)
		for (int v = 0; v < 256; ++v) {
			Data bad = p;
			bad[i] = static_cast<std::uint8_t>(v);
			(void)read_segment(bad);
		}
}

TEST(Hello, HostOfHttp) {
	EXPECT_EQ(read_target(text("GET / HTTP/1.1\r\nAccept: x\r\nhOsT:  Example.com:8080 \r\n\r\n")).name, "example.com");
	EXPECT_EQ(read_target(text("GET / HTTP/1.1\r\nHost: exam")).status, Status::need_more);
	EXPECT_EQ(read_target(text("PO")).status, Status::need_more);
	EXPECT_EQ(read_target(text("GET / HTTP/1.0\r\n\r\nHost: no.example\r\n")).status, Status::unknown);
}

TEST(Hello, Segments) {
	const auto a = read_segment(packet4(tcp(77, 0x02, {})));
	ASSERT_TRUE(a);
	EXPECT_TRUE(a->syn);
	EXPECT_EQ(a->seq, 77u);
	const Data six = packet6(tcp(5, 0x18, {1, 2, 3}));
	const auto b = read_segment(six);
	ASSERT_TRUE(b);
	EXPECT_EQ(b->payload.size(), 3u);
	EXPECT_NE(a->flow, b->flow);
	EXPECT_FALSE(read_segment(packet4(tcp(1, 2, {}), 17)));
}

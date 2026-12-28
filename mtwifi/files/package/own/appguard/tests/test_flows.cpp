#include "bytes.hpp"
#include "flows.hpp"

#include <array>
#include <gtest/gtest.h>

using namespace appguard;

static Segment part(std::uint32_t seq, Bytes b, std::string flow = "a") { return {std::move(flow), seq, false, b}; }

TEST(Flows, AnyOrderAndAcrossTheEndOfTheNumbers) {
	const Data d = records(hello("video.tiktok.com", 2000));
	const Bytes b(d);
	for (const std::uint32_t start : {1000u, 0xffffff00u}) {
		for (const auto &order : {std::array{0, 1, 2}, std::array{0, 2, 1}, std::array{2, 1, 0}, std::array{1, 0, 2}}) {
			Flows f;
			f.add({"a", start - 1, true, {}}, 0);
			Target t;
			for (const int i : order) {
				const auto at = static_cast<std::size_t>(i) * 700;
				t = f.add(part(start + static_cast<std::uint32_t>(at), i == 2 ? b.subspan(at) : b.subspan(at, 700)), 0);
			}
			EXPECT_EQ(t.name, "video.tiktok.com");
			EXPECT_EQ(f.size(), 0u);
		}
	}
}

TEST(Flows, OverlapAndRepetition) {
	const Data d = records(hello("line.me", 1000));
	const Bytes b(d);
	Flows f;
	f.add({"a", 9, true, {}}, 0);
	f.add(part(10, b.first(600)), 0);
	f.add(part(10, b.first(600)), 0);
	EXPECT_EQ(f.add(part(510, b.subspan(500)), 0).name, "line.me");
}

TEST(Flows, FirstSegmentSentAgainIsStillRecognised) {
	const Data d = records(hello("line.me"));
	Flows f;
	EXPECT_EQ(f.add(part(10, d), 0).name, "line.me");
}

TEST(Flows, NeverGrowsWithoutEnd) {
	Flows f;
	for (int i = 0; i < 5000; ++i)
		f.add({"flow" + std::to_string(i), 1, true, {}}, i / 1000);
	EXPECT_LE(f.size(), Flows::max_flows);

	Flows g;
	g.add({"a", 0, true, {}}, 0);
	const Data junk(1400, 0x16);
	Target t{Status::need_more, {}};
	for (std::uint32_t i = 0; i < 40 && t.status == Status::need_more; ++i)
		t = g.add(part(5000 + i * 1400, junk), 0);
	EXPECT_EQ(t.status, Status::unknown);
	EXPECT_EQ(g.size(), 0u);
}

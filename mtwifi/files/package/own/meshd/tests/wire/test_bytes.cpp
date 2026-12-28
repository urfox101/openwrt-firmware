#include <gtest/gtest.h>

#include "mesh/al.hpp"
#include "mesh/engine.hpp"
#include "mesh/uplink.hpp"

using namespace mesh;

TEST(Mac, ParsesOnlyTheFullForm) {
	const auto mac = MacAddr::parse("d8:B0:20:ff:46:01");
	ASSERT_TRUE(mac);
	EXPECT_EQ(mac->str(), "d8:b0:20:ff:46:01");
	for (const char* bad : {"", "d8:b0:20:ff:46", "d8-b0-20-ff-46-01", "d8:b0:20:ff:46:0g", "d8:b0:20:ff:46:01 ", "+8:b0:20:ff:46:01"})
		EXPECT_FALSE(MacAddr::parse(bad)) << bad;
}

TEST(Reader, StaysFailedAfterReadingPastTheEnd) {
	const Bytes data{1, 2, 3};
	Reader reader{data};
	EXPECT_EQ(reader.u16(), 0x0102);
	EXPECT_EQ(reader.u16(), 0);
	EXPECT_FALSE(reader.ok());
	EXPECT_EQ(reader.u8(), 0);
	EXPECT_FALSE(reader.done());
}

TEST(Writer, IsBigEndian) { EXPECT_EQ(Writer{}.u8(1).u16(0x0203).u32(0x04050607).text("a").data(), (Bytes{1, 2, 3, 4, 5, 6, 7, 'a'})); }

TEST(Networks, OneRuleForNamesAndKeys) {
	const auto ok = [](std::string ssid, std::string key, Security security = Security::wpa2) {
		return usable({std::move(ssid), security, std::move(key), true, false});
	};
	EXPECT_TRUE(ok("Home", "12345678"));
	EXPECT_TRUE(ok("\xE5\xAE\xB6", std::string(63, '~'), Security::wpa3));
	EXPECT_TRUE(ok("Home", std::string(64, 'a')));
	EXPECT_FALSE(ok("Home", std::string(64, 'a'), Security::wpa2_wpa3));
	EXPECT_FALSE(ok("Home", std::string(64, 'g')));
	EXPECT_FALSE(ok("Home", "1234567"));
	EXPECT_FALSE(ok("Home", "12345678\xC3\xA9"));
	EXPECT_FALSE(ok("Home", "1234\n5678"));
	EXPECT_FALSE(ok("", "12345678"));
	EXPECT_FALSE(ok(std::string(33, 'a'), "12345678"));
	EXPECT_FALSE(ok("a\nb", "12345678"));
	EXPECT_FALSE(usable({"Home", Security::wpa2, "12345678", false, false}));
}

TEST(Units, RcpiAndOperatingClass) {
	EXPECT_EQ(dbm_to_rcpi(-75), 70);
	EXPECT_EQ(dbm_to_rcpi(-200), 0);
	EXPECT_EQ(rcpi_to_dbm(70), -75);
	EXPECT_EQ(op_class_20mhz(1), 81);
	EXPECT_EQ(op_class_20mhz(149), 125);
	EXPECT_EQ(op_class_20mhz(35), 0);
}

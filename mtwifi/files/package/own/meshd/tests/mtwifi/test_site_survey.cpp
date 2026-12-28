#include <gtest/gtest.h>

#include "mesh/mtwifi.hpp"
#include "sample_config.hpp"
#include "sample_survey.hpp"
#include "site_survey.hpp"

namespace mesh::mtwifi {
namespace {

using namespace mesh::test;

const MacAddr kOther{{0x02, 0xAB, 0, 0, 0, 9}};

TEST(SiteSurvey, Records) {
	const auto text = survey_head(3) + survey_record(0, 1, "Home", kOther) + survey_record(1, 149, "", kAbove) + survey_record(63, 36, "x", kOther);
	const std::vector<SurveyEntry> expected{{0, 1, kOther, "Home", true}, {1, 149, kAbove, "", true}, {63, 36, kOther, "x", true}};
	EXPECT_EQ(parse_site_survey(text), expected);
	EXPECT_TRUE(parse_site_survey("").empty());
	EXPECT_TRUE(parse_site_survey(survey_head(0)).empty());
	EXPECT_TRUE(parse_site_survey(kSurveyPastTheEnd).empty());
	EXPECT_TRUE(parse_site_survey("ra0       get_site_survey:\nNo BssInfo\n").empty());
}

TEST(SiteSurvey, NamesOfAnyOctets) {
	std::string all;
	for (int c{1}; c < 256; ++c) all += static_cast<char>(c);
	for (std::size_t at{0}; at < all.size(); ++at) {
		const auto name = all.substr(at, 32);
		const auto text = survey_head(2) + survey_record(0, 44, name, kAbove) + survey_record(1, 36, "Home", kOther);
		const auto entries = parse_site_survey(text);
		ASSERT_EQ(entries.size(), 2U) << at;
		EXPECT_EQ(entries[0], (SurveyEntry{0, 44, kAbove, name.substr(0, name.find_last_not_of(' ') + 1), true}));
		EXPECT_EQ(entries[1], (SurveyEntry{1, 36, kOther, "Home", true}));
	}
	// A name that looks like the beginning of a record, or like an address.
	for (const std::string name : {"\n1   36  Home", "\n1   36  02:ab:00:00:00:01      ", "02:ab:00:00:00:01", "\n\n\n", "1   36  1   36  1   36  1   36  "}) {
		const auto entries = parse_site_survey(survey_record(0, 149, name, kOther));
		ASSERT_EQ(entries.size(), 1U) << name;
		EXPECT_EQ(entries[0].bssid, kOther);
		EXPECT_EQ(entries[0].channel, 149);
	}
	EXPECT_EQ(parse_site_survey(survey_record(0, 149, std::string(32, '\0'), kOther)).size(), 1U);
}

TEST(SiteSurvey, BrokenRecordsAreLeftOut) {
	const auto good = survey_record(1, 44, "Home", kAbove);
	auto wrong = [&](std::size_t at, std::string_view with) {
		auto text = good;
		text.replace(at, with.size(), with);
		EXPECT_TRUE(parse_site_survey(text).empty()) << text;
		EXPECT_EQ(parse_site_survey(text + good).size(), 1U) << text;
	};
	wrong(0, " ");
	wrong(0, "64");
	wrong(0, "-1");
	wrong(0, "1234");
	wrong(4, "0 ");
	wrong(4, "256");
	wrong(4, "4 4");
	wrong(4, "    ");
	wrong(40, "x");
	wrong(41, "zz");
	wrong(43, "-");
	wrong(58, "0");
	for (std::size_t size{0}; size <= 58; ++size) EXPECT_TRUE(parse_site_survey(std::string_view(good).substr(0, size)).empty()) << size;
	EXPECT_EQ(parse_site_survey(std::string_view(good).substr(0, 59)).size(), 1U);
}

TEST(SiteSurvey, IsBounded) {
	std::string text;
	for (int i{0}; i < 5000; ++i) text += survey_record(i % 64, 36, "Home", kOther);
	EXPECT_EQ(parse_site_survey(text).size(), kMaxSurveyEntries);
	EXPECT_TRUE(parse_site_survey(std::string(kMaxSurveyText, '\n') + survey_record(0, 36, "Home", kOther)).empty());
	EXPECT_TRUE(parse_site_survey(std::string(1000000, '1')).empty());
}

TEST(SiteSurvey, Security) {
	const auto wpa2 = [](const char* security) { return parse_site_survey(survey_record(0, 36, "", kAbove, security)).at(0).wpa2; };
	EXPECT_TRUE(wpa2("WPA2PSK/AES"));
	for (const auto* other : {"OPEN/NONE", "WPA2PSKWPA3PSK/AES", "WPA3PSK/AES", "WPAPSKWPA2PSK/TKIPAES", "WPA2PSK/TKIP", "WPA2/AES", "FT-WPA2PSK/AES", ""}) {
		EXPECT_FALSE(wpa2(other)) << other;
	}
	EXPECT_FALSE(parse_site_survey(survey_record(0, 36, "", kAbove).substr(0, 60)).at(0).wpa2);
}

TEST(SiteSurvey, ShownNames) {
	EXPECT_EQ(shown_name("mesh-0a1b2c"), "mesh-0a1b2c");
	EXPECT_EQ(shown_name("trailing  "), "trailing");
	EXPECT_EQ(shown_name(""), "");
	EXPECT_EQ(shown_name("\xE5\xAE\xB6"), "0xE5AEB6");
	EXPECT_EQ(
	    shown_name("\x01" + std::string(31, 'A')), "0x01" + [] {
		    std::string rest;
		    for (int i{0}; i < 13; ++i) rest += "41";
		    return rest;
	    }());
}

TEST(SiteSurvey, AddressesOfOneUnit) {
	const MacAddr one{{0x02, 0x0C, 0x43, 0x25, 0x60, 0x70}};
	for (int number{0}; number < 16; ++number) {
		auto other = one;
		other.octets[3] = static_cast<std::uint8_t>(0x05 | (number << 4));
		EXPECT_TRUE(same_unit(one, other));
	}
	for (std::size_t octet{0}; octet < 6; ++octet) {
		for (int bit{0}; bit < 8; ++bit) {
			auto other = one;
			other.octets[octet] ^= static_cast<std::uint8_t>(1U << bit);
			EXPECT_EQ(same_unit(one, other), octet == 3 && bit >= 4) << octet << " " << bit;
		}
	}
	const MacAddr factory{{0x00, 0x0C, 0x43, 0x25, 0x60, 0x70}};  // of the first network, which never changes
	EXPECT_FALSE(same_unit(factory, factory));
}

TEST(SiteSurvey, ChannelOfOneAccessPoint) {
	EXPECT_EQ(channel_of({{0, 36, kOther}, {1, 149, kAbove}}, kAbove), 149);
	EXPECT_EQ(channel_of({{0, 149, kAbove}, {1, 149, kAbove}}, kAbove), 149);
	EXPECT_FALSE(channel_of({{0, 36, kOther}}, kAbove));
	EXPECT_FALSE(channel_of({}, kAbove));
	EXPECT_FALSE(channel_of({{0, 36, kAbove}, {1, 149, kAbove}}, kAbove));
}

}  // namespace
}  // namespace mesh::mtwifi

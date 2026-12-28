#include <gtest/gtest.h>

#include "platform/uci_text.hpp"

using namespace mesh::platform;
using Values = std::vector<std::string>;

TEST(UciText, ReadsNamedAndAnonymousSections) {
	const auto package = parse_uci(
	    "package wireless\n"
	    "# a comment\n"
	    "\n"
	    "config wifi-device 'MT7981_1_1'\n"
	    "\toption band '2g'\n"
	    "config wifi-iface\n"
	    "\toption ssid \"My home\"   # trailing comment\n"
	    "\toption empty ''\n");
	ASSERT_TRUE(package);
	ASSERT_EQ(package->sections.size(), 2U);
	EXPECT_EQ(package->find("MT7981_1_1")->get("band"), "2g");
	EXPECT_EQ(package->sections[1].name, "");
	EXPECT_EQ(package->sections[1].get("ssid"), "My home");
	EXPECT_NE(package->sections[1].find("empty"), nullptr);
	EXPECT_EQ(package->find(""), nullptr);
	EXPECT_EQ(package->find("nothing"), nullptr);
}

TEST(UciText, AllWaysOfQuoting) {
	const auto package = parse_uci(
	    "config t s\n"
	    "option plain word\n"
	    "option single 'a \"b\" \\n #c;'\n"
	    "option dbl \"a 'b' \\\"c\\\" \\\\ #;\"\n"
	    "option apostrophe 'it'\\''s'\n"
	    "option mixed ab'c d'\"e f\"g\\ h\n"
	    "option lines 'one\ntwo'\n"
	    "option joined one\\\ntwo\n"
	    "option 'quoted_name' x; option next y\n");
	ASSERT_TRUE(package);
	const auto& s = package->sections.at(0);
	EXPECT_EQ(s.get("plain"), "word");
	EXPECT_EQ(s.get("single"), "a \"b\" \\n #c;");
	EXPECT_EQ(s.get("dbl"), "a 'b' \"c\" \\ #;");
	EXPECT_EQ(s.get("apostrophe"), "it's");
	EXPECT_EQ(s.get("mixed"), "abc de fg h");
	EXPECT_EQ(s.get("lines"), "one\ntwo");
	EXPECT_EQ(s.get("joined"), "onetwo");
	EXPECT_EQ(s.get("quoted_name"), "x");
	EXPECT_EQ(s.get("next"), "y");
}

TEST(UciText, ListsAndRepeatedOptions) {
	const auto package = parse_uci("config t s\nlist a 1\nlist a '2 3'\noption b 'x  y'\noption c 1\noption c 2\nconfig t s\noption d 4\n");
	ASSERT_TRUE(package);
	ASSERT_EQ(package->sections.size(), 1U);
	const auto& s = package->sections[0];
	EXPECT_EQ(s.list("a"), (Values{"1", "2 3"}));
	EXPECT_EQ(s.list("b"), (Values{"x", "y"}));
	EXPECT_EQ(s.get("c"), "2");
	EXPECT_EQ(s.get("d"), "4");
	EXPECT_TRUE(s.list("missing").empty());
}

TEST(UciText, WindowsLineBreaksAndNoFinalNewline) {
	const auto package = parse_uci("config t s\r\n\toption a 'b'\r\n\toption c d");
	ASSERT_TRUE(package);
	EXPECT_EQ(package->sections[0].get("a"), "b");
	EXPECT_EQ(package->sections[0].get("c"), "d");
}

TEST(UciText, Flags) {
	const auto package = parse_uci("config t s\noption a 1\noption b off\noption c maybe\n");
	ASSERT_TRUE(package);
	const auto& s = package->sections[0];
	EXPECT_TRUE(s.flag("a", false));
	EXPECT_FALSE(s.flag("b", true));
	EXPECT_TRUE(s.flag("c", true));
	EXPECT_FALSE(s.flag("missing", false));
}

TEST(UciText, RefusesWhatUciRefuses) {
	for (const std::string text : {"option a b\n", "config\n", "config t 'bad name'\n", "config t s\noption a\n", "config t s\noption a b c\n",
	                               "config t s\noption a 'open\n", "config t s\noption a \"open\n", "nonsense x\n", "config t s\noption a.b c\n"}) {
		EXPECT_FALSE(parse_uci(text)) << text;
	}
	EXPECT_FALSE(parse_uci(std::string_view{"config t\0x s\n", 13}));
	EXPECT_FALSE(parse_uci(std::string(kMaxUciText + 1, '\n')));
}

TEST(UciText, EveryPrefixIsHandled) {
	const std::string text{"config t 's'\n\toption a \"x\\\"y\"\n\tlist b 'it'\\''s' # z\n"};
	for (std::size_t n{0}; n <= text.size(); ++n) (void)parse_uci(std::string_view{text}.substr(0, n));
	EXPECT_TRUE(parse_uci(text));
	EXPECT_TRUE(parse_uci(""));
}

TEST(UciText, QuotedValuesReadBackTheSame) {
	for (const std::string value : {"", "plain", "it's", "''", "a\"b\\c", "#;$(reboot)`x`", "\xE5\xAE\xB6\xFF"}) {
		const auto quoted = uci_quote(value);
		ASSERT_TRUE(quoted);
		const auto package = parse_uci("config t s\noption a " + *quoted + "\n");
		ASSERT_TRUE(package) << value;
		EXPECT_EQ(package->sections[0].get("a"), value);
	}
	EXPECT_FALSE(uci_quote("a\nb"));
	EXPECT_FALSE(uci_quote("a\rb"));
	EXPECT_FALSE(uci_quote(std::string_view{"a\0b", 3}));
}

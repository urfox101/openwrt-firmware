#include <gtest/gtest.h>

#include <algorithm>

#include "helpers.hpp"
#include "vectors.hpp"

using namespace mesh;
using namespace mesh::wsc;
using namespace mesh::wsc::detail;
using helpers::find;
using helpers::from_hex;

class Vectors : public testing::TestWithParam<vectors::Case> {
protected:
	void SetUp() override {
		const auto& vector = GetParam();
		m1 = from_hex(vector.m1);
		m2 = from_hex(vector.m2);
		private_key = from_hex(vector.registrar_private);
		nonce = from_hex(vector.registrar_nonce);
		const auto mac = Reader{find(m1, Attribute::mac_address)}.mac();
		ASSERT_TRUE(derive_keys(private_key, find(m1, Attribute::public_key), find(m1, Attribute::enrollee_nonce), mac, nonce, keys));
	}

	Bytes m1, m2, private_key, nonce;
	SessionKeys keys;
};

TEST_P(Vectors, PublicKey) {
	auto octets = private_key;
	const RandomSource fixed = [&](std::span<std::uint8_t> target) { std::ranges::copy(private_key, target.begin()); };
	const auto key = generate_key_pair(fixed, octets);
	ASSERT_TRUE(key);
	EXPECT_EQ(octets, private_key);
	EXPECT_TRUE(std::ranges::equal(*key, find(m2, Attribute::public_key)));
}

TEST_P(Vectors, Authenticator) {
	EXPECT_TRUE(verify_authenticator(keys, m1, m2));
	auto changed = m1;
	changed.back() ^= 1U;
	EXPECT_FALSE(verify_authenticator(keys, changed, m2));
	Writer rebuilt;
	rebuilt.bytes(ByteView{m2}.first(m2.size() - header_size - tag_size));
	ASSERT_TRUE(append_authenticator(keys, m1, rebuilt));
	EXPECT_EQ(rebuilt.data(), m2);
}

TEST_P(Vectors, Settings) {
	const auto sealed = find(m2, Attribute::encrypted_settings);
	EXPECT_TRUE(std::ranges::equal(sealed.first(block_size), from_hex(GetParam().iv)));
	const auto settings = open_settings(keys, sealed);
	ASSERT_TRUE(settings);
	EXPECT_FALSE(settings->teardown);
	EXPECT_EQ(settings->bss.ssid, GetParam().ssid);
	EXPECT_EQ(settings->bss.key, GetParam().passphrase);
}

TEST_P(Vectors, InspectM1) {
	const auto info = inspect_m1(m1);
	ASSERT_TRUE(info);
	EXPECT_EQ(info->band, GetParam().rf_bands == 1 ? Band::ghz2 : Band::ghz5);
	EXPECT_EQ(info->al_mac.str(), "02:00:00:a0:d9:50");
}

INSTANTIATE_TEST_SUITE_P(Meshkeeper, Vectors, testing::ValuesIn(vectors::cases), [](const auto& item) { return "case_" + std::string{item.param.name}; });

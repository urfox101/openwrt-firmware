#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <type_traits>

#include "helpers.hpp"

using namespace mesh;
using namespace mesh::wsc;
using namespace mesh::wsc::detail;
using helpers::find;
using helpers::replace;

namespace {

const MacAddr agent_mac{{0x02, 0x11, 0x22, 0x33, 0x44, 0x55}};

DeviceDescription description(const std::string& name) {
	DeviceDescription device;
	device.uuid.fill(0x5A);
	device.manufacturer = "Maker";
	device.model_name = "EA0326GMP";
	device.model_number = "1";
	device.serial = "0001";
	device.device_name = name;
	return device;
}

const RandomSource& random_source() {
	static const RandomSource source = system_random();
	return source;
}

Enrollee enrollee(bool wpa3 = true, Band band = Band::ghz5) { return {agent_mac, band, wpa3, description("agent"), random_source()}; }

BssConfig network(std::string ssid = "Home", std::string key = "correct horse", Security security = Security::wpa2) {
	BssConfig bss;
	bss.ssid = std::move(ssid);
	bss.key = std::move(key);
	bss.security = security;
	return bss;
}

std::optional<std::vector<Bytes>> reply(ByteView m1, const std::vector<BssConfig>& networks) {
	return build_m2(m1, networks, description("controller"), random_source());
}

// p + offset for offsets -2 to 1; p is written out here, independent of the implementation.
Bytes prime_plus(int offset) {
	Bytes p = helpers::from_hex(
	    "ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd129024e088a67cc74020bbea63b139b22514a08798e3404ddef9519b3cd3a431b302b0a6df25f1437"
	    "4fe1356d6d51c245e485b576625e7ec6f44c42e9a637ed6b0bff5cb6f406b7edee386bfb5a899fa5ae9f24117c4b1fe649286651ece45b3dc2007cb8a163bf05"
	    "98da48361c55d39a69163fa8fd24cf5f83655d23dca3ad961c62f356208552bb9ed529077096966d670c354e4abc9804f1746c08ca237327ffffffffffffffff");
	for (std::size_t i = p.size(); offset > 0 && i-- > 0;) {
		if (++p[i] != 0) break;
	}
	if (offset < 0) p.back() = static_cast<std::uint8_t>(p.back() + offset);
	return p;
}

// A controller that can be told to misbehave: everything it sends carries valid tags.
struct Forger {
	explicit Forger(ByteView peer_m1) : m1{peer_m1.begin(), peer_m1.end()} {
		// Private key 8 gives the public key 256, which fits in two octets.
		private_key.back() = 8;
	}

	Bytes settings(const std::function<void(SecretBytes&)>& fill) {
		derive();
		SecretBytes plain;
		fill(plain);
		return *seal_settings(keys, plain, Block{});
	}

	// Attributes in an order nobody else uses.
	Bytes message(ByteView sealed) {
		derive();
		Writer m2;
		put(m2, Attribute::encrypted_settings, sealed);
		put(m2, Attribute::public_key, public_key);
		put(m2, Attribute::registrar_nonce, nonce);
		put(m2, Attribute::enrollee_nonce, find(m1, Attribute::enrollee_nonce));
		put(m2, Attribute::message_type, Bytes{0x05});
		EXPECT_TRUE(append_authenticator(keys, m1, m2));
		return m2.take();
	}

	Bytes message(const std::function<void(SecretBytes&)>& fill) { return message(settings(fill)); }

	void derive() { ASSERT_TRUE(derive_keys(private_key, find(m1, Attribute::public_key), find(m1, Attribute::enrollee_nonce), agent_mac, nonce, keys)); }

	Bytes m1;
	Bytes private_key = Bytes(public_key_size);
	Bytes public_key{0x01, 0x00};
	Bytes nonce = Bytes(nonce_size, 0x33);
	SessionKeys keys;
};

void put_text(SecretBytes& out, Attribute id, std::string_view text) { put(out, id, Bytes(text.begin(), text.end())); }

void put_basic(SecretBytes& out, std::string_view ssid = "Home", std::uint16_t auth = 0x0020, std::uint16_t cipher = 0x0008,
               std::string_view key = "12345678") {
	put_text(out, Attribute::network_key, key);
	put_u16(out, Attribute::encryption_type, cipher);
	put_u16(out, Attribute::auth_type, auth);
	put_text(out, Attribute::ssid, ssid);
}

}  // namespace

static_assert(std::is_nothrow_move_constructible_v<Enrollee> && !std::is_copy_constructible_v<Enrollee>);

TEST(Wsc, InspectReportsWhatTheAgentSent) {
	for (const auto band : {Band::ghz2, Band::ghz5}) {
		for (const bool wpa3 : {false, true}) {
			const auto info = inspect_m1(enrollee(wpa3, band).m1());
			ASSERT_TRUE(info);
			EXPECT_EQ(info->al_mac, agent_mac);
			EXPECT_EQ(info->band, band);
			EXPECT_EQ(info->supports_wpa3, wpa3);
			EXPECT_EQ(info->manufacturer, "Maker");
			EXPECT_EQ(info->model_name, "EA0326GMP");
			EXPECT_EQ(info->device_name, "agent");
		}
	}
}

TEST(Wsc, CutsLongDescriptions) {
	auto device = description(std::string(70000, 'd'));
	device.manufacturer.assign(70000, 'm');
	const Enrollee agent{agent_mac, Band::ghz2, false, device, random_source()};
	const auto info = inspect_m1(agent.m1());
	ASSERT_TRUE(info);
	EXPECT_EQ(info->manufacturer.size(), 64U);
	EXPECT_EQ(info->device_name.size(), 32U);
	EXPECT_LT(agent.m1().size(), 700U);
	const auto received = inspect_m1(replace(enrollee().m1(), Attribute::device_name, Bytes(5000, 'x')));
	ASSERT_TRUE(received);
	EXPECT_EQ(received->device_name.size(), 32U);
}

TEST(Wsc, CarriesOneToFourNetworks) {
	std::string octets;
	for (int i = 0; i < 32; ++i) octets.push_back(static_cast<char>(i * 8));  // starts with NUL
	std::vector<BssConfig> all{network(octets, std::string(63, '~'), Security::wpa2_wpa3), network("a", std::string(64, 'A'), Security::wpa3),
	                           network("\xff\n", "12345678"), network("Backhaul", "with spaces ok", Security::wpa2)};
	all[1].backhaul = true;
	all[2].fronthaul = false;
	all[3].fronthaul = false;
	all[3].backhaul = true;
	const auto agent = enrollee();
	for (std::size_t count = 1; count <= all.size(); ++count) {
		const std::vector<BssConfig> networks(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(count));
		const auto messages = reply(agent.m1(), networks);
		ASSERT_TRUE(messages);
		ASSERT_EQ(messages->size(), count);
		for (std::size_t i = 0; i < count; ++i) {
			const auto settings = agent.open_m2((*messages)[i]);
			ASSERT_TRUE(settings) << i;
			EXPECT_FALSE(settings->teardown);
			EXPECT_TRUE(settings->bss == networks[i]) << i;
			for (std::size_t other = 0; other < i; ++other) {
				for (const auto id : {Attribute::registrar_nonce, Attribute::public_key}) {
					EXPECT_FALSE(std::ranges::equal(find((*messages)[i], id), find((*messages)[other], id)));
				}
			}
		}
	}
}

TEST(Wsc, EmptyListTearsDown) {
	const auto agent = enrollee();
	const auto messages = reply(agent.m1(), {});
	ASSERT_TRUE(messages);
	ASSERT_EQ(messages->size(), 1U);
	const auto settings = agent.open_m2(messages->front());
	ASSERT_TRUE(settings);
	EXPECT_TRUE(settings->teardown);
}

TEST(Wsc, DowngradesForAgentsWithoutWpa3) {
	const auto agent = enrollee(false);
	// Only the uplink joins this one, and with another security it could not.
	{
		auto link = network("mesh", "correct horse", Security::wpa3);
		link.fronthaul = false;
		link.backhaul = true;
		const auto messages = reply(agent.m1(), {link});
		ASSERT_TRUE(messages);
		EXPECT_EQ(agent.open_m2(messages->at(0))->bss, link);
	}
	for (const auto security : {Security::wpa2, Security::wpa2_wpa3, Security::wpa3}) {
		const auto messages = reply(agent.m1(), {network("Home", "12345678", security)});
		ASSERT_TRUE(messages);
		const auto settings = agent.open_m2(messages->front());
		ASSERT_TRUE(settings);
		EXPECT_EQ(settings->bss.security, Security::wpa2);
	}
}

TEST(Wsc, RefusesToSendUnusableNetworks) {
	const auto agent = enrollee();
	const std::vector<BssConfig> bad{network("Home", ""),
	                                 network("Home", "1234567"),
	                                 network("Home", std::string(64, 'g')),
	                                 network("Home", std::string(65, 'a')),
	                                 network("Home", "line\nbreak"),
	                                 network("", "12345678"),
	                                 network(std::string(33, 's'), "12345678")};
	for (const auto& bss : bad) EXPECT_FALSE(reply(agent.m1(), {network(), bss}));
}

TEST(Wsc, OpensAnyOrderAndAShortPublicKey) {
	const auto agent = enrollee();
	const auto settings = agent.open_m2(Forger{agent.m1()}.message([](SecretBytes& out) { put_basic(out); }));
	ASSERT_TRUE(settings);
	EXPECT_EQ(settings->bss.ssid, "Home");
	EXPECT_EQ(settings->bss.key, "12345678");
	EXPECT_FALSE(settings->bss.fronthaul);
	EXPECT_FALSE(settings->bss.backhaul);
}

TEST(Wsc, AnswersAnM1WithAShortPublicKey) {
	const auto m1 = replace(enrollee().m1(), Attribute::public_key, Bytes{0x01, 0x00});
	const auto messages = reply(m1, {network()});
	ASSERT_TRUE(messages);
	const auto& m2 = messages->front();
	Bytes private_key(public_key_size);
	private_key.back() = 8;
	SessionKeys keys;
	ASSERT_TRUE(
	    derive_keys(private_key, find(m2, Attribute::public_key), find(m1, Attribute::enrollee_nonce), agent_mac, find(m2, Attribute::registrar_nonce), keys));
	EXPECT_TRUE(verify_authenticator(keys, m1, m2));
	const auto sealed = find(m2, Attribute::encrypted_settings);
	Block iv{};
	std::ranges::copy(sealed.first(block_size), iv.begin());
	SecretBytes plain;
	plain.append(sealed.subspan(block_size));
	ASSERT_TRUE(decrypt(keys, iv, plain.span()));
	EXPECT_TRUE(std::ranges::equal(find(plain.view(), Attribute::mac_address), agent_mac.octets));
	const auto settings = open_settings(keys, sealed);
	ASSERT_TRUE(settings);
	EXPECT_TRUE(settings->bss == network());
}

TEST(Wsc, ReadsEveryVendorExtension) {
	const auto agent = enrollee();
	const auto open = [&](const std::vector<Bytes>& extensions, bool with_network = true) {
		return agent.open_m2(Forger{agent.m1()}.message([&](SecretBytes& out) {
			for (const auto& extension : extensions) put(out, Attribute::vendor_extension, extension);
			if (with_network) put_basic(out);
		}));
	};
	const auto both =
	    open({{0x00, 0x50, 0xF2, 0x06, 0x01, 0x10}, {0x00}, {0x00, 0x37, 0x2A, 0x00, 0x01, 0x20, 0x06, 0x01, 0x20}, {0x00, 0x37, 0x2A, 0x06, 0x01, 0x40}});
	ASSERT_TRUE(both);
	EXPECT_FALSE(both->teardown);
	EXPECT_TRUE(both->bss.fronthaul);
	EXPECT_TRUE(both->bss.backhaul);
	for (const bool with_network : {true, false}) {
		const auto teardown = open({{0x00, 0x37, 0x2A, 0x06, 0x01, 0x10}, {0x00, 0x37, 0x2A, 0x06, 0x01, 0x20}}, with_network);
		ASSERT_TRUE(teardown);
		EXPECT_TRUE(teardown->teardown);
		EXPECT_TRUE(teardown->bss.key.empty());
	}
	EXPECT_FALSE(open({{0x00, 0x37, 0x2A, 0x06, 0x02, 0x20}}));  // runs past the end
	EXPECT_FALSE(open({{0x00, 0x37, 0x2A, 0x06, 0x00}}));
	EXPECT_FALSE(open({{0x00, 0x37, 0x2A, 0x06}}));
}

TEST(Wsc, RejectsSettingsItCannotUse) {
	const auto agent = enrollee();
	const auto opens = [&](const std::function<void(SecretBytes&)>& fill) { return agent.open_m2(Forger{agent.m1()}.message(fill)).has_value(); };
	const std::string hex(64, 'f');
	EXPECT_TRUE(opens([&](SecretBytes& out) { put_basic(out, std::string(32, 's'), 0x0060, 0x0008, hex); }));
	EXPECT_FALSE(opens([](SecretBytes& out) { put_basic(out, ""); }));
	EXPECT_FALSE(opens([](SecretBytes& out) { put_basic(out, std::string(33, 's')); }));
	EXPECT_FALSE(opens([](SecretBytes& out) { put_basic(out, "Open", 0x0001, 0x0001, ""); }));
	EXPECT_FALSE(opens([](SecretBytes& out) { put_basic(out, "Home", 0x0002); }));
	EXPECT_FALSE(opens([](SecretBytes& out) { put_basic(out, "Home", 0x0020, 0x0004); }));
	EXPECT_FALSE(opens([](SecretBytes& out) { put_basic(out, "Home", 0x0020, 0x0008, "1234567"); }));
	EXPECT_FALSE(opens([](SecretBytes& out) { put_basic(out, "Home", 0x0020, 0x0008, std::string(64, 'x')); }));
	EXPECT_FALSE(opens([](SecretBytes& out) { put_basic(out, "Home", 0x0020, 0x0008, std::string(65, 'a')); }));
	EXPECT_FALSE(opens([](SecretBytes& out) { put_basic(out, "Home", 0x0020, 0x0008, std::string_view{"1234\0005678", 9}); }));
	EXPECT_FALSE(opens([](SecretBytes&) {}));
	EXPECT_FALSE(opens([](SecretBytes& out) {
		put_basic(out);
		put_text(out, Attribute::ssid, "Second");
	}));
	EXPECT_FALSE(opens([](SecretBytes& out) {
		put_basic(out);
		out.append(Bytes{0x10});  // half a header
	}));
}

TEST(Wsc, ChecksPaddingAndKeyWrapAuthenticator) {
	const auto agent = enrollee();
	Forger peer{agent.m1()};
	peer.derive();
	const auto seal = [&](std::uint8_t tag_change, std::uint8_t last, std::uint8_t before_last) {
		SecretBytes plain;
		put_basic(plain, "Home!");
		auto tag = *make_tag(peer.keys, {plain.view()});
		tag[7] = static_cast<std::uint8_t>(tag[7] ^ tag_change);
		put(plain, Attribute::key_wrap_authenticator, tag);
		const auto count = block_size - plain.size() % block_size;
		Bytes padding(count, static_cast<std::uint8_t>(count));
		if (last != 0xFF) padding.back() = last;
		if (before_last != 0xFF && count > 1) padding[count - 2] = before_last;
		plain.append(padding);
		EXPECT_TRUE(encrypt(peer.keys, Block{}, plain.span()));
		Bytes sealed(block_size);
		sealed.insert(sealed.end(), plain.view().begin(), plain.view().end());
		return peer.message(ByteView{sealed});
	};
	EXPECT_TRUE(agent.open_m2(seal(0, 0xFF, 0xFF)));
	EXPECT_FALSE(agent.open_m2(seal(1, 0xFF, 0xFF)));
	EXPECT_FALSE(agent.open_m2(seal(0, 0, 0xFF)));
	EXPECT_FALSE(agent.open_m2(seal(0, 17, 0xFF)));
	EXPECT_FALSE(agent.open_m2(seal(0, 0xFE, 0xFF)));
	for (const auto size : {0U, 1U, 15U, 16U, 31U, 33U}) EXPECT_FALSE(agent.open_m2(peer.message(ByteView{Bytes(size)}))) << size;
}

TEST(Wsc, RejectsPublicKeysOutsideTheRange) {
	const auto agent = enrollee();
	const auto m1 = agent.m1();
	const auto m2 = reply(m1, {network()})->front();
	Bytes too_long(public_key_size + 1);
	too_long.back() = 5;
	for (const auto& key :
	     {Bytes{}, Bytes{0}, Bytes{1}, Bytes(public_key_size), prime_plus(-1), prime_plus(0), prime_plus(1), Bytes(public_key_size, 0xFF), too_long}) {
		EXPECT_FALSE(valid_public_key(key));
		EXPECT_FALSE(inspect_m1(replace(m1, Attribute::public_key, key)));
		EXPECT_FALSE(reply(replace(m1, Attribute::public_key, key), {network()}));
		EXPECT_FALSE(agent.open_m2(replace(m2, Attribute::public_key, key)));
	}
	EXPECT_TRUE(valid_public_key(Bytes{2}));
	EXPECT_TRUE(valid_public_key(prime_plus(-2)));
}

TEST(Wsc, SurvivesARandomSourceWithoutEntropy) {
	for (const std::uint8_t octet : Bytes{0x00, 0xFF}) {
		const RandomSource fixed = [octet](std::span<std::uint8_t> target) { std::ranges::fill(target, octet); };
		const Enrollee agent{agent_mac, Band::ghz2, true, description("agent"), fixed};
		const auto messages = build_m2(agent.m1(), {network()}, description("controller"), fixed);
		ASSERT_TRUE(messages);
		EXPECT_TRUE(agent.open_m2(messages->front()));
	}
}

TEST(Wsc, RejectsEveryFlippedBitOfAnM2) {
	const auto agent = enrollee();
	auto m2 = reply(agent.m1(), {network()})->front();
	for (std::size_t bit = 0; bit < m2.size() * 8; ++bit) {
		const auto mask = static_cast<std::uint8_t>(1U << (bit % 8));
		m2[bit / 8] ^= mask;
		EXPECT_FALSE(agent.open_m2(m2)) << "bit " << bit;
		m2[bit / 8] ^= mask;
	}
	EXPECT_TRUE(agent.open_m2(m2));
}

TEST(Wsc, RejectsEveryTruncation) {
	const auto agent = enrollee();
	const auto m1 = agent.m1();
	auto m2 = reply(m1, {network()})->front();
	for (std::size_t size = 0; size < m2.size(); ++size) EXPECT_FALSE(agent.open_m2(ByteView{m2}.first(size))) << size;
	m2.push_back(0);
	EXPECT_FALSE(agent.open_m2(m2));

	// A cut M1 may still hold all we need, but the agent must refuse the reply to it.
	for (std::size_t size = 0; size < m1.size(); ++size) {
		const auto messages = reply(ByteView{m1}.first(size), {network()});
		if (messages) {
			EXPECT_FALSE(agent.open_m2(messages->front())) << size;
		}
	}
}

TEST(Wsc, RejectsRepliesToAnotherM1) {
	const auto agent = enrollee();
	const auto other = enrollee();
	const auto m2 = reply(other.m1(), {network()})->front();
	EXPECT_TRUE(other.open_m2(m2));
	EXPECT_FALSE(agent.open_m2(m2));
	EXPECT_FALSE(agent.open_m2(replace(m2, Attribute::enrollee_nonce, find(agent.m1(), Attribute::enrollee_nonce))));
	EXPECT_FALSE(agent.open_m2(agent.m1()));
	EXPECT_FALSE(reply(m2, {network()}));
	EXPECT_FALSE(inspect_m1(m2));
}

TEST(Wsc, RejectsRepliesToAChangedM1) {
	const auto agent = enrollee();
	auto m1 = agent.m1();
	std::size_t answered{0};
	for (std::size_t i = 0; i < m1.size(); ++i) {
		const auto mask = static_cast<std::uint8_t>(1U << (i % 8));
		m1[i] ^= mask;
		if (const auto messages = reply(m1, {network()})) {
			++answered;
			EXPECT_FALSE(agent.open_m2(messages->front())) << i;
		}
		m1[i] ^= mask;
	}
	EXPECT_GT(answered, 200U);
	EXPECT_TRUE(agent.open_m2(reply(m1, {network()})->front()));
}

TEST(Wsc, RejectsM1WithBadFields) {
	const auto m1 = enrollee().m1();
	EXPECT_FALSE(inspect_m1({}));
	for (const auto id : {Attribute::message_type, Attribute::mac_address, Attribute::enrollee_nonce, Attribute::public_key, Attribute::rf_bands}) {
		EXPECT_FALSE(inspect_m1(replace(m1, id, {}))) << static_cast<int>(id);
		auto twice = m1;
		Writer extra;
		put(extra, id, find(m1, id));
		twice.insert(twice.end(), extra.data().begin(), extra.data().end());
		EXPECT_FALSE(inspect_m1(twice)) << static_cast<int>(id);
	}
	for (const std::uint8_t band : Bytes{0x00, 0x03, 0x04}) EXPECT_FALSE(inspect_m1(replace(m1, Attribute::rf_bands, Bytes{band})));
}

TEST(Wsc, MovingHandsOverTheKey) {
	auto first = enrollee();
	const auto m2 = reply(first.m1(), {network()})->front();
	Enrollee second{std::move(first)};
	EXPECT_TRUE(second.open_m2(m2));
	EXPECT_FALSE(first.open_m2(m2));  // NOLINT(bugprone-use-after-move): a moved-from object must be inert
	EXPECT_TRUE(first.m1().empty());
	auto third = enrollee();
	third = std::move(second);
	EXPECT_TRUE(third.open_m2(m2));
	EXPECT_FALSE(second.open_m2(m2));
}

TEST(Wsc, SystemRandomFillsLargeBuffers) {
	Bytes data(5000);
	random_source()(data);
	EXPECT_LT(std::ranges::count(data, 0), 100);
	Bytes more(5000);
	random_source()(more);
	EXPECT_NE(data, more);
}

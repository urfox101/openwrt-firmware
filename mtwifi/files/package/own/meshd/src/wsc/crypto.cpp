#include "crypto.hpp"

#include <mbedtls/aes.h>
#include <mbedtls/bignum.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace mesh::wsc {
namespace detail {
namespace {

// RFC 3526 group 5, generator 2. mbedTLS 3 no longer ships this prime.
constexpr PublicKey prime{
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xc9, 0x0f, 0xda, 0xa2, 0x21, 0x68, 0xc2, 0x34, 0xc4, 0xc6, 0x62, 0x8b, 0x80, 0xdc, 0x1c, 0xd1,
    0x29, 0x02, 0x4e, 0x08, 0x8a, 0x67, 0xcc, 0x74, 0x02, 0x0b, 0xbe, 0xa6, 0x3b, 0x13, 0x9b, 0x22, 0x51, 0x4a, 0x08, 0x79, 0x8e, 0x34, 0x04, 0xdd,
    0xef, 0x95, 0x19, 0xb3, 0xcd, 0x3a, 0x43, 0x1b, 0x30, 0x2b, 0x0a, 0x6d, 0xf2, 0x5f, 0x14, 0x37, 0x4f, 0xe1, 0x35, 0x6d, 0x6d, 0x51, 0xc2, 0x45,
    0xe4, 0x85, 0xb5, 0x76, 0x62, 0x5e, 0x7e, 0xc6, 0xf4, 0x4c, 0x42, 0xe9, 0xa6, 0x37, 0xed, 0x6b, 0x0b, 0xff, 0x5c, 0xb6, 0xf4, 0x06, 0xb7, 0xed,
    0xee, 0x38, 0x6b, 0xfb, 0x5a, 0x89, 0x9f, 0xa5, 0xae, 0x9f, 0x24, 0x11, 0x7c, 0x4b, 0x1f, 0xe6, 0x49, 0x28, 0x66, 0x51, 0xec, 0xe4, 0x5b, 0x3d,
    0xc2, 0x00, 0x7c, 0xb8, 0xa1, 0x63, 0xbf, 0x05, 0x98, 0xda, 0x48, 0x36, 0x1c, 0x55, 0xd3, 0x9a, 0x69, 0x16, 0x3f, 0xa8, 0xfd, 0x24, 0xcf, 0x5f,
    0x83, 0x65, 0x5d, 0x23, 0xdc, 0xa3, 0xad, 0x96, 0x1c, 0x62, 0xf3, 0x56, 0x20, 0x85, 0x52, 0xbb, 0x9e, 0xd5, 0x29, 0x07, 0x70, 0x96, 0x96, 0x6d,
    0x67, 0x0c, 0x35, 0x4e, 0x4a, 0xbc, 0x98, 0x04, 0xf1, 0x74, 0x6c, 0x08, 0xca, 0x23, 0x73, 0x27, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

constexpr std::size_t digest_size{32};

class Mpi {
public:
	Mpi() { mbedtls_mpi_init(&value_); }
	~Mpi() { mbedtls_mpi_free(&value_); }  // also wipes
	Mpi(const Mpi&) = delete;
	Mpi& operator=(const Mpi&) = delete;

	mbedtls_mpi* get() { return &value_; }
	[[nodiscard]] bool read(ByteView data) { return mbedtls_mpi_read_binary(&value_, data.data(), data.size()) == 0; }
	// Left-padded with zeros to the size of the target.
	[[nodiscard]] bool write(std::span<std::uint8_t> target) const { return mbedtls_mpi_write_binary(&value_, target.data(), target.size()) == 0; }

private:
	mbedtls_mpi value_;
};

// 2 <= value <= p-2
bool in_range(Mpi& value) {
	Mpi limit;
	return limit.read(prime) && mbedtls_mpi_sub_int(limit.get(), limit.get(), 1) == 0 && mbedtls_mpi_cmp_int(value.get(), 1) > 0 &&
	       mbedtls_mpi_cmp_mpi(value.get(), limit.get()) < 0;
}

// result = base ^ exponent mod p
bool power(Mpi& base, ByteView exponent, std::span<std::uint8_t> result) {
	Mpi secret;
	Mpi modulus;
	Mpi out;
	return secret.read(exponent) && modulus.read(prime) && mbedtls_mpi_exp_mod(out.get(), base.get(), secret.get(), modulus.get(), nullptr) == 0 &&
	       out.write(result);
}

bool hmac(ByteView key, std::initializer_list<ByteView> parts, std::span<std::uint8_t> digest) {
	mbedtls_md_context_t context;
	mbedtls_md_init(&context);
	bool ok = mbedtls_md_setup(&context, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1) == 0 && mbedtls_md_hmac_starts(&context, key.data(), key.size()) == 0;
	for (const auto part : parts) ok = ok && mbedtls_md_hmac_update(&context, part.data(), part.size()) == 0;
	ok = ok && mbedtls_md_hmac_finish(&context, digest.data()) == 0;
	mbedtls_md_free(&context);
	return ok;
}

bool crypt(const SessionKeys& keys, Block iv, std::span<std::uint8_t> data, int mode) {
	mbedtls_aes_context context;
	mbedtls_aes_init(&context);
	constexpr unsigned bits{128};
	const int prepared =
	    mode == MBEDTLS_AES_ENCRYPT ? mbedtls_aes_setkey_enc(&context, keys.wrap.data(), bits) : mbedtls_aes_setkey_dec(&context, keys.wrap.data(), bits);
	// mbedTLS changes the IV, which is why it is passed by value.
	const bool ok = prepared == 0 && mbedtls_aes_crypt_cbc(&context, mode, data.size(), iv.data(), data.data(), data.data()) == 0;
	mbedtls_aes_free(&context);
	return ok;
}

}  // namespace

void wipe(std::span<std::uint8_t> data) {
	if (!data.empty()) mbedtls_platform_zeroize(data.data(), data.size());
}

void SecretBytes::append(ByteView value) {
	if (data_.capacity() - data_.size() < value.size()) {
		Bytes larger;
		larger.reserve(std::max<std::size_t>(256, 2 * (data_.size() + value.size())));
		larger.assign(data_.begin(), data_.end());
		wipe(data_);
		data_ = std::move(larger);
	}
	data_.insert(data_.end(), value.begin(), value.end());
}

SessionKeys::~SessionKeys() {
	wipe(auth);
	wipe(wrap);
}

std::optional<PublicKey> generate_key_pair(const RandomSource& random, std::span<std::uint8_t> private_key) {
	if (private_key.size() != public_key_size) return std::nullopt;
	random(private_key);
	// A real generator practically never leaves the range; the fixed octets of a test may.
	Mpi value;
	if (!value.read(private_key)) return std::nullopt;
	if (!in_range(value)) {
		private_key.front() &= 0x7F;
		private_key.back() |= 0x02;
	}
	Mpi generator;
	PublicKey result{};
	if (mbedtls_mpi_lset(generator.get(), 2) != 0 || !power(generator, private_key, result)) return std::nullopt;
	return result;
}

bool valid_public_key(ByteView key) {
	Mpi value;
	return !key.empty() && key.size() <= public_key_size && value.read(key) && in_range(value);
}

bool derive_keys(ByteView private_key, ByteView peer_public_key, ByteView enrollee_nonce, const MacAddr& enrollee_mac, ByteView registrar_nonce,
                 SessionKeys& keys) {
	if (private_key.empty() || !valid_public_key(peer_public_key)) return false;
	Mpi peer;
	SecretBytes shared{public_key_size};
	if (!peer.read(peer_public_key) || !power(peer, private_key, shared.span())) return false;

	SecretBytes dh_key{digest_size};
	SecretBytes derivation_key{digest_size};
	if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), shared.view().data(), shared.size(), dh_key.span().data()) != 0) return false;
	if (!hmac(dh_key.view(), {enrollee_nonce, enrollee_mac.octets, registrar_nonce}, derivation_key.span())) return false;

	constexpr std::string_view label{"Wi-Fi Easy and Secure Key Derivation"};
	const Bytes label_octets(label.begin(), label.end());
	constexpr std::array<std::uint8_t, 4> length{0, 0, 0x02, 0x80};  // 640 bits
	SecretBytes secrets{3 * digest_size};
	for (std::uint8_t block = 0; block < 3; ++block) {
		const std::array<std::uint8_t, 4> counter{0, 0, 0, static_cast<std::uint8_t>(block + 1)};
		if (!hmac(derivation_key.view(), {counter, label_octets, length}, secrets.span().subspan(block * digest_size, digest_size))) return false;
	}
	std::ranges::copy(secrets.view().first(keys.auth.size()), keys.auth.begin());
	std::ranges::copy(secrets.view().subspan(keys.auth.size(), keys.wrap.size()), keys.wrap.begin());
	return true;
}

std::optional<Tag> make_tag(const SessionKeys& keys, std::initializer_list<ByteView> parts) {
	std::array<std::uint8_t, digest_size> digest{};
	if (!hmac(keys.auth, parts, digest)) return std::nullopt;
	Tag tag{};
	std::copy_n(digest.begin(), tag.size(), tag.begin());
	return tag;
}

bool equal_constant_time(ByteView left, ByteView right) {
	if (left.size() != right.size()) return false;
	volatile std::uint8_t difference{0};
	for (std::size_t i = 0; i < left.size(); ++i) difference = static_cast<std::uint8_t>(difference | (left[i] ^ right[i]));
	return difference == 0;
}

bool encrypt(const SessionKeys& keys, Block iv, std::span<std::uint8_t> data) { return crypt(keys, iv, data, MBEDTLS_AES_ENCRYPT); }
bool decrypt(const SessionKeys& keys, Block iv, std::span<std::uint8_t> data) { return crypt(keys, iv, data, MBEDTLS_AES_DECRYPT); }

}  // namespace detail

namespace {

class Generator {
public:
	Generator() {
		mbedtls_entropy_init(&entropy_);
		mbedtls_ctr_drbg_init(&drbg_);
		if (mbedtls_ctr_drbg_seed(&drbg_, mbedtls_entropy_func, &entropy_, nullptr, 0) != 0) {
			release();
			throw std::runtime_error("random generator: no entropy");
		}
	}
	~Generator() { release(); }
	Generator(const Generator&) = delete;
	Generator& operator=(const Generator&) = delete;

	void fill(std::span<std::uint8_t> target) {
		while (!target.empty()) {
			const auto part = target.first(std::min<std::size_t>(target.size(), MBEDTLS_CTR_DRBG_MAX_REQUEST));
			if (mbedtls_ctr_drbg_random(&drbg_, part.data(), part.size()) != 0) throw std::runtime_error("random generator failed");
			target = target.subspan(part.size());
		}
	}

private:
	void release() {
		mbedtls_ctr_drbg_free(&drbg_);
		mbedtls_entropy_free(&entropy_);
	}

	mbedtls_entropy_context entropy_;
	mbedtls_ctr_drbg_context drbg_;
};

}  // namespace

RandomSource system_random() {
	return [generator = std::make_shared<Generator>()](std::span<std::uint8_t> target) { generator->fill(target); };
}

}  // namespace mesh::wsc

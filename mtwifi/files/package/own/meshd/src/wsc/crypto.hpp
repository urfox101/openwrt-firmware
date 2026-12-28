#pragma once
// Internal to the wsc module (and its tests): the arithmetic of docs/protocol.md
// sections 7.1 and 7.2. mbedTLS stays in crypto.cpp.

#include <array>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>

#include "mesh/bytes.hpp"
#include "mesh/wsc.hpp"

namespace mesh::wsc::detail {

inline constexpr std::size_t public_key_size{192};
inline constexpr std::size_t nonce_size{16};
inline constexpr std::size_t block_size{16};
inline constexpr std::size_t tag_size{8};

using PublicKey = std::array<std::uint8_t, public_key_size>;
using Nonce = std::array<std::uint8_t, nonce_size>;
using Block = std::array<std::uint8_t, block_size>;
using Tag = std::array<std::uint8_t, tag_size>;

void wipe(std::span<std::uint8_t> data);

// Growing buffer that never leaves a copy of its contents on the heap.
class SecretBytes {
public:
	explicit SecretBytes(std::size_t size = 0) : data_(size) {}
	~SecretBytes() { wipe(data_); }
	SecretBytes(const SecretBytes&) = delete;
	SecretBytes& operator=(const SecretBytes&) = delete;

	void append(ByteView value);
	[[nodiscard]] std::span<std::uint8_t> span() { return data_; }
	[[nodiscard]] ByteView view() const { return data_; }
	[[nodiscard]] std::size_t size() const { return data_.size(); }

private:
	Bytes data_;
};

struct SessionKeys {
	std::array<std::uint8_t, 32> auth{};
	std::array<std::uint8_t, 16> wrap{};

	SessionKeys() = default;
	~SessionKeys();
	SessionKeys(const SessionKeys&) = delete;
	SessionKeys& operator=(const SessionKeys&) = delete;
};

// Fills private_key (public_key_size octets) and returns its public half.
[[nodiscard]] std::optional<PublicKey> generate_key_pair(const RandomSource& random, std::span<std::uint8_t> private_key);
// 1 to 192 octets with a value from 2 to p-2.
[[nodiscard]] bool valid_public_key(ByteView key);
[[nodiscard]] bool derive_keys(ByteView private_key, ByteView peer_public_key, ByteView enrollee_nonce, const MacAddr& enrollee_mac, ByteView registrar_nonce,
                               SessionKeys& keys);

// First 8 octets of HMAC-SHA-256 over the concatenated parts.
[[nodiscard]] std::optional<Tag> make_tag(const SessionKeys& keys, std::initializer_list<ByteView> parts);
[[nodiscard]] bool equal_constant_time(ByteView left, ByteView right);

// AES-128-CBC in place; data is a multiple of the block size.
[[nodiscard]] bool encrypt(const SessionKeys& keys, Block iv, std::span<std::uint8_t> data);
[[nodiscard]] bool decrypt(const SessionKeys& keys, Block iv, std::span<std::uint8_t> data);

}  // namespace mesh::wsc::detail

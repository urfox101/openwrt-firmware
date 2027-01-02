#include "sha1.hpp"

#include <algorithm>
#include <bit>

namespace downloads {

void Sha1::block(const std::uint8_t* p) {
	std::array<std::uint32_t, 80> w{};
	for (std::size_t i{0}; i < 16; ++i) {
		w[i] = std::uint32_t{p[4 * i]} << 24U | std::uint32_t{p[4 * i + 1]} << 16U | std::uint32_t{p[4 * i + 2]} << 8U | p[4 * i + 3];
	}
	for (std::size_t i{16}; i < 80; ++i) w[i] = std::rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	auto [a, b, c, d, e] = state_;
	for (std::size_t i{0}; i < 80; ++i) {
		const std::uint32_t f{i < 20 ? ((b & c) | (~b & d)) + 0x5A827999U
		                      : i < 40 ? (b ^ c ^ d) + 0x6ED9EBA1U
		                      : i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDCU
		                               : (b ^ c ^ d) + 0xCA62C1D6U};
		const std::uint32_t next{std::rotl(a, 5) + f + e + w[i]};
		e = d;
		d = c;
		c = std::rotl(b, 30);
		b = a;
		a = next;
	}
	state_[0] += a;
	state_[1] += b;
	state_[2] += c;
	state_[3] += d;
	state_[4] += e;
}

void Sha1::add(std::span<const std::uint8_t> data) {
	while (!data.empty()) {
		const std::size_t used{static_cast<std::size_t>(size_ % 64)};
		if (used == 0 && data.size() >= 64) {
			block(data.data());
			size_ += 64;
			data = data.subspan(64);
			continue;
		}
		const auto n = std::min(64 - used, data.size());
		std::copy_n(data.begin(), n, rest_.begin() + static_cast<std::ptrdiff_t>(used));
		size_ += n;
		data = data.subspan(n);
		if (size_ % 64 == 0) block(rest_.data());
	}
}

Digest Sha1::finish() {
	const std::uint64_t bits{size_ * 8};
	const std::uint8_t one{0x80};
	const std::uint8_t zero{0};
	add({&one, 1});
	while (size_ % 64 != 56) add({&zero, 1});
	std::array<std::uint8_t, 8> length{};
	for (std::size_t i{0}; i < 8; ++i) length[i] = static_cast<std::uint8_t>(bits >> (56 - 8 * i));
	add(length);
	Digest digest{};
	for (std::size_t i{0}; i < 20; ++i) digest[i] = static_cast<std::uint8_t>(state_[i / 4] >> (24 - 8 * (i % 4)));
	return digest;
}

Digest sha1(std::span<const std::uint8_t> data) {
	Sha1 hash;
	hash.add(data);
	return hash.finish();
}

}  // namespace downloads

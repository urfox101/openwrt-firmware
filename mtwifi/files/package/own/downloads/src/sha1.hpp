#pragma once
// SHA-1, which BitTorrent uses for its pieces.

#include <array>
#include <cstdint>
#include <span>

namespace downloads {

using Digest = std::array<std::uint8_t, 20>;

class Sha1 {
public:
	void add(std::span<const std::uint8_t> data);
	[[nodiscard]] Digest finish();

private:
	void block(const std::uint8_t* p);

	std::array<std::uint32_t, 5> state_{0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U};
	std::array<std::uint8_t, 64> rest_{};
	std::uint64_t size_{0};
};

[[nodiscard]] Digest sha1(std::span<const std::uint8_t> data);

}  // namespace downloads

#pragma once
// The files of a torrent as one long row of bytes.

#include <span>
#include <string>
#include <vector>

#include "system.hpp"
#include "torrent.hpp"

namespace downloads {

class Storage {
public:
	Storage(std::string directory, const Info& info);

	// Creates directories and files. False, with errno, when that is impossible.
	[[nodiscard]] bool create();
	[[nodiscard]] bool read(std::uint64_t at, std::span<std::uint8_t> data);
	[[nodiscard]] bool write(std::uint64_t at, std::span<const std::uint8_t> data);
	[[nodiscard]] bool sync();
	[[nodiscard]] std::uint32_t piece_length(std::uint32_t piece) const;
	[[nodiscard]] bool verify(std::uint32_t piece);

private:
	template <typename Each>
	bool ranges(std::uint64_t at, std::size_t size, Each each);
	// Only a few files are open at a time: a torrent can have thousands.
	[[nodiscard]] int open_file(std::size_t index);

	struct Open {
		std::size_t index{0};
		Fd fd;
		std::uint64_t used{0};
	};

	std::string directory_;
	const Info& info_;
	std::vector<std::uint64_t> starts_;
	std::vector<Open> open_;
	std::uint64_t uses_{0};
};

}  // namespace downloads

#include "storage.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>

namespace downloads {

Storage::Storage(std::string directory, const Info& info) : directory_{std::move(directory)}, info_{info} {
	std::uint64_t at{0};
	for (const auto& file : info_.files) {
		starts_.push_back(at);
		at += file.size;
	}
}

bool Storage::create() {
	for (const auto& file : info_.files) {
		for (auto slash = file.path.find('/'); slash != std::string::npos; slash = file.path.find('/', slash + 1)) {
			const auto path = directory_ + "/" + file.path.substr(0, slash);
			struct stat s {};
			if (mkdir(path.c_str(), 0777) != 0 && errno != EEXIST) return false;
			if (lstat(path.c_str(), &s) != 0) return false;
			if (!S_ISDIR(s.st_mode)) return errno = ENOTDIR, false;
		}
		const Fd fd{open((directory_ + "/" + file.path).c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0666)};
		struct stat s {};
		if (!fd || fstat(fd.get(), &s) != 0) return false;
		if (!S_ISREG(s.st_mode)) return errno = EINVAL, false;
		// The files grow while they are written: FAT would fill them with zeros first.
		struct statfs system {};
		if (fstatfs(fd.get(), &system) == 0 && system.f_type == 0x4D44 && file.size >= (std::uint64_t{1} << 32U)) return errno = EFBIG, false;
		if (static_cast<std::uint64_t>(s.st_size) > file.size && ftruncate(fd.get(), static_cast<off_t>(file.size)) != 0) return false;
	}
	return true;
}

int Storage::open_file(std::size_t index) {
	++uses_;
	for (auto& open : open_) {
		if (open.index == index) {
			open.used = uses_;
			return open.fd.get();
		}
	}
	Fd fd{open((directory_ + "/" + info_.files[index].path).c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
	if (!fd) return -1;
	if (open_.size() >= 32) open_.erase(std::ranges::min_element(open_, {}, &Open::used));
	open_.push_back({index, std::move(fd), uses_});
	return open_.back().fd.get();
}

template <typename Each>
bool Storage::ranges(std::uint64_t at, std::size_t size, Each each) {
	if (at > info_.size || size > info_.size - at) return errno = EINVAL, false;
	auto index = static_cast<std::size_t>(std::ranges::upper_bound(starts_, at) - starts_.begin()) - 1;
	std::size_t done{0};
	while (done < size) {
		const std::uint64_t inside{at + done - starts_[index]};
		const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(size - done, info_.files[index].size - inside));
		if (n > 0) {
			const int fd{open_file(index)};
			if (fd < 0 || !each(fd, inside, done, n)) return false;
			done += n;
		}
		++index;
	}
	return true;
}

bool Storage::read(std::uint64_t at, std::span<std::uint8_t> data) {
	return ranges(at, data.size(), [&](int fd, std::uint64_t inside, std::size_t done, std::size_t n) {
		while (n > 0) {
			const auto got = pread(fd, &data[done], n, static_cast<off_t>(inside));
			if (got < 0 && errno == EINTR) continue;
			if (got <= 0) return false;
			done += static_cast<std::size_t>(got);
			inside += static_cast<std::uint64_t>(got);
			n -= static_cast<std::size_t>(got);
		}
		return true;
	});
}

bool Storage::write(std::uint64_t at, std::span<const std::uint8_t> data) {
	return ranges(at, data.size(), [&](int fd, std::uint64_t inside, std::size_t done, std::size_t n) {
		while (n > 0) {
			const auto put = pwrite(fd, &data[done], n, static_cast<off_t>(inside));
			if (put < 0 && errno == EINTR) continue;
			if (put <= 0) return false;
			done += static_cast<std::size_t>(put);
			inside += static_cast<std::uint64_t>(put);
			n -= static_cast<std::size_t>(put);
		}
		return true;
	});
}

bool Storage::sync() {
	bool good{true};
	for (const auto& open : open_) good = fsync(open.fd.get()) == 0 && good;
	return good;
}

std::uint32_t Storage::piece_length(std::uint32_t piece) const {
	const std::uint64_t start{std::uint64_t{piece} * info_.piece_size};
	return static_cast<std::uint32_t>(std::min<std::uint64_t>(info_.piece_size, info_.size - start));
}

bool Storage::verify(std::uint32_t piece) {
	Sha1 hash;
	std::vector<std::uint8_t> part(std::min<std::size_t>(info_.piece_size, 256 * 1024));
	const std::uint64_t start{std::uint64_t{piece} * info_.piece_size};
	const std::uint32_t length{piece_length(piece)};
	for (std::uint32_t done{0}; done < length;) {
		const auto n = std::min<std::size_t>(part.size(), length - done);
		const std::span data{part.data(), n};
		if (!read(start + done, data)) return false;
		hash.add(data);
		done += static_cast<std::uint32_t>(n);
	}
	return hash.finish() == info_.pieces[piece];
}

}  // namespace downloads

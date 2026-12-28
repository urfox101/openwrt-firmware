#include "platform/system.hpp"

#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/wireless.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <memory>

#include "mesh/platform.hpp"

namespace mesh::platform {
namespace {

std::string net_path(const std::string& interface, std::string_view entry) {
	return std::string{"/sys/class/net/"}.append(interface).append("/").append(entry);
}

int read_number(const std::string& path) {
	const std::string text{read_line(path)};
	int value{0};
	std::from_chars(text.data(), text.data() + text.size(), value);
	return value;
}

}  // namespace

std::optional<std::string> read_file(const std::string& path, std::size_t limit) {
	const UniqueFd fd{::open(path.c_str(), O_RDONLY | O_CLOEXEC)};
	if (!fd) return std::nullopt;
	std::string text;
	std::array<char, 4096> buffer;
	for (;;) {
		const ssize_t size{::read(fd.get(), buffer.data(), buffer.size())};
		if (size < 0 && errno == EINTR) continue;
		if (size < 0) return std::nullopt;
		if (size == 0) return text;
		text.append(buffer.data(), static_cast<std::size_t>(size));
		if (text.size() > limit) return std::nullopt;
	}
}

bool write_all_fd(int fd, std::string_view text) {
	std::size_t done{0};
	while (done < text.size()) {
		const ssize_t n{::write(fd, text.data() + done, text.size() - done)};
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return false;
		done += static_cast<std::size_t>(n);
	}
	return true;
}

bool write_private_file(const std::string& path, std::string_view text) {
	const std::string directory{path.substr(0, path.rfind('/'))};
	if (::mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST) return false;
	const std::string fresh{path + ".new"};
	::unlink(fresh.c_str());
	UniqueFd fd{::open(fresh.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
	if (!fd) return false;
	const bool written{write_all_fd(fd.get(), text) && ::fsync(fd.get()) == 0};
	fd.reset();
	if (written && ::rename(fresh.c_str(), path.c_str()) == 0) {
		const UniqueFd parent{::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
		return parent && ::fsync(parent.get()) == 0;
	}
	::unlink(fresh.c_str());
	return false;
}

std::string read_line(const std::string& path) {
	const auto text = read_file(path, 4096);
	return text ? text->substr(0, text->find('\n')) : std::string{};
}

std::optional<UciPackage> read_uci_file(const std::string& path) {
	const auto text = read_file(path);
	return text ? parse_uci(*text) : std::nullopt;
}

FileStamp file_stamp(const std::string& path) {
	struct stat info {};
	if (::stat(path.c_str(), &info) != 0) return {};
	return {static_cast<std::int64_t>(info.st_ino), info.st_size, info.st_mtim.tv_sec, info.st_mtim.tv_nsec};
}

MacAddr interface_mac(const std::string& name) { return MacAddr::parse(read_line(net_path(name, "address"))).value_or(MacAddr{}); }

std::string interface_address(const std::string& name) {
	const UniqueFd fd{::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)};
	ifreq request{};
	if (!fd || name.size() >= sizeof request.ifr_name) return {};
	name.copy(request.ifr_name, sizeof request.ifr_name - 1);
	if (::ioctl(fd.get(), SIOCGIFADDR, &request) != 0) return {};
	sockaddr_in address{};
	std::memcpy(&address, &request.ifr_addr, sizeof address);
	std::array<char, INET_ADDRSTRLEN> text{};
	return ::inet_ntop(AF_INET, &address.sin_addr, text.data(), text.size()) == nullptr ? std::string{} : std::string{text.data()};
}

bool forwarding(const std::string& bridge, const std::string& interface) { return read_line(net_path(bridge, "brif/" + interface + "/state")) == "3"; }

bool in_bridge(const std::string& bridge, const std::string& interface) { return ::access(net_path(bridge, "brif/" + interface).c_str(), F_OK) == 0; }

std::vector<InterfaceFacts> bridge_members(const std::string& bridge) {
	std::vector<InterfaceFacts> members;
	const std::unique_ptr<DIR, int (*)(DIR*)> directory{::opendir(net_path(bridge, "brif").c_str()), [](DIR* d) { return ::closedir(d); }};
	if (!directory) return members;
	while (const dirent * entry{::readdir(directory.get())}) {
		if (entry->d_name[0] == '.' || members.size() >= kMaxPorts) continue;
		InterfaceFacts facts;
		facts.name = entry->d_name;
		facts.index = read_number(net_path(facts.name, "ifindex"));
		facts.mac = interface_mac(facts.name);
		facts.up = read_line(net_path(facts.name, "carrier")) == "1";
		facts.wireless = ::access(net_path(facts.name, "wireless").c_str(), F_OK) == 0 || ::access(net_path(facts.name, "phy80211").c_str(), F_OK) == 0 ||
		                 wireless_name(facts.name);
		if (!facts.wireless && facts.up) facts.speed_mbps = std::max(0, read_number(net_path(facts.name, "speed")));
		if (facts.index > 0) members.push_back(std::move(facts));
	}
	std::ranges::sort(members, {}, &InterfaceFacts::name);
	return members;
}

std::optional<MacAddr> associated_bssid(const std::string& interface) {
	const UniqueFd fd{::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)};
	iwreq request{};
	if (!fd || interface.size() >= sizeof request.ifr_name) return std::nullopt;
	interface.copy(request.ifr_name, sizeof request.ifr_name - 1);
	if (::ioctl(fd.get(), SIOCGIWAP, &request) != 0) return std::nullopt;
	MacAddr mac;
	std::memcpy(mac.octets.data(), request.u.ap_addr.sa_data, mac.octets.size());
	if (mac.is_zero() || mac.is_multicast()) return std::nullopt;
	return mac;
}

}  // namespace mesh::platform

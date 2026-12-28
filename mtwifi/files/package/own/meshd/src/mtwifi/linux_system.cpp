#include <arpa/inet.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <signal.h>
#include <spawn.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

// After the headers of the C library, which define the same structures.
#include <linux/sockios.h>
#include <linux/wireless.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <map>
#include <utility>

#include "driver.hpp"
#include "driver_abi.hpp"

extern char** environ;

namespace mesh::mtwifi {
namespace {

constexpr int kReceiveBuffer{1024 * 1024};
constexpr std::size_t kMaxMessage{16 * 1024};
constexpr std::size_t kMaxFile{256 * 1024};
constexpr std::size_t kMaxOutput{16 * 1024};

class Descriptor {
public:
	Descriptor() = default;
	explicit Descriptor(int value) : value_{value} {}
	~Descriptor() { reset(); }
	Descriptor(Descriptor&& other) noexcept : value_{std::exchange(other.value_, -1)} {}
	Descriptor& operator=(Descriptor&& other) noexcept {
		if (this != &other) {
			reset();
			value_ = std::exchange(other.value_, -1);
		}
		return *this;
	}
	Descriptor(const Descriptor&) = delete;
	Descriptor& operator=(const Descriptor&) = delete;

	[[nodiscard]] int get() const { return value_; }
	explicit operator bool() const { return value_ >= 0; }
	void reset() {
		if (value_ >= 0) ::close(value_);
		value_ = -1;
	}

private:
	int value_{-1};
};

bool write_all(int descriptor, std::string_view data) {
	while (!data.empty()) {
		const auto count = ::write(descriptor, data.data(), data.size());
		if (count < 0 && errno == EINTR) continue;
		if (count <= 0) return false;
		data.remove_prefix(static_cast<std::size_t>(count));
	}
	return true;
}

void set_name(char (&target)[IFNAMSIZ], const std::string& name) {
	std::memset(target, 0, sizeof(target));
	name.copy(target, sizeof(target) - 1);
}

struct Child {
	pid_t pid{-1};
	Descriptor handle;  // becomes readable when the process ends
	Descriptor output;  // a file in memory, so nobody has to read along
	bool stopped{false};
};

class LinuxSystem final : public System {
public:
	bool open() {
		control_ = Descriptor{::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)};
		events_ = Descriptor{::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_ROUTE)};
		epoll_ = Descriptor{::epoll_create1(EPOLL_CLOEXEC)};
		if (!control_ || !events_ || !epoll_) return false;
		if (::setsockopt(events_.get(), SOL_SOCKET, SO_RCVBUFFORCE, &kReceiveBuffer, sizeof(kReceiveBuffer)) != 0) {
			::setsockopt(events_.get(), SOL_SOCKET, SO_RCVBUF, &kReceiveBuffer, sizeof(kReceiveBuffer));
		}
		sockaddr_nl address{};
		address.nl_family = AF_NETLINK;
		address.nl_groups = RTMGRP_LINK;
		return ::bind(events_.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 && watch(events_.get());
	}

	int set(const std::string& interface, const std::string& command) override {
		std::string text{command};  // the driver writes into it
		iwreq request{};
		set_name(request.ifr_name, interface);
		request.u.data.pointer = text.data();
		request.u.data.length = static_cast<__u16>(text.size() + 1);
		return ::ioctl(control_.get(), abi::kIoctlSet, &request) < 0 ? errno : 0;
	}

	bool write_oid(const std::string& interface, std::uint16_t oid, ByteView data) override {
		Bytes copy(data.begin(), data.end());
		return oid_call(interface, oid, copy).has_value();
	}

	std::optional<Bytes> read_oid(const std::string& interface, std::uint16_t oid, std::size_t size) override {
		// With room to spare, should the driver answer with more than expected.
		Bytes data(size + 1024);
		const auto length = oid_call(interface, oid, data);
		if (!length || *length < size) return std::nullopt;
		Bytes out(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(size));
		::explicit_bzero(data.data(), data.size());
		return out;
	}

	std::optional<std::uint8_t> channel(const std::string& interface) override {
		iwreq request{};
		set_name(request.ifr_name, interface);
		if (::ioctl(control_.get(), SIOCGIWFREQ, &request) < 0 || request.u.freq.e != 0) return std::nullopt;
		if (request.u.freq.m < 1 || request.u.freq.m > 196) return std::nullopt;
		return static_cast<std::uint8_t>(request.u.freq.m);
	}

	std::optional<MacAddr> peer(const std::string& uplink) override {
		iwreq request{};
		set_name(request.ifr_name, uplink);
		if (::ioctl(control_.get(), SIOCGIWAP, &request) < 0) return std::nullopt;
		MacAddr mac;
		std::memcpy(mac.octets.data(), request.u.ap_addr.sa_data, mac.octets.size());
		return mac.is_zero() || mac.is_multicast() ? std::nullopt : std::optional{mac};
	}

	std::optional<std::int8_t> tx_power_dbm(const std::string& interface) override {
		iwreq request{};
		set_name(request.ifr_name, interface);
		if (::ioctl(control_.get(), SIOCGIWTXPOW, &request) < 0) return std::nullopt;
		const auto value = request.u.txpower.value;
		return value < 0 || value > 40 ? std::nullopt : std::optional{static_cast<std::int8_t>(value)};
	}

	std::uint32_t index(const std::string& interface) override { return ::if_nametoindex(interface.c_str()); }

	std::optional<MacAddr> address(const std::string& interface) override {
		auto request = ifreq_for(interface);
		if (::ioctl(control_.get(), SIOCGIFHWADDR, &request) < 0 || request.ifr_hwaddr.sa_family != ARPHRD_ETHER) return std::nullopt;
		MacAddr mac;
		std::memcpy(mac.octets.data(), request.ifr_hwaddr.sa_data, mac.octets.size());
		return mac;
	}

	bool up(const std::string& interface) override {
		auto request = ifreq_for(interface);
		return ::ioctl(control_.get(), SIOCGIFFLAGS, &request) == 0 && (request.ifr_flags & IFF_UP) != 0;
	}

	bool carrier(const std::string& interface) override {
		const auto text = read_file("/sys/class/net/" + interface + "/carrier");  // cannot be read while down
		return text && text->starts_with('1');
	}

	std::string ipv4(const std::string& interface) override {
		auto request = ifreq_for(interface);
		if (::ioctl(control_.get(), SIOCGIFADDR, &request) < 0 || request.ifr_addr.sa_family != AF_INET) return {};
		sockaddr_in address{};
		std::memcpy(&address, &request.ifr_addr, sizeof(address));
		std::array<char, INET_ADDRSTRLEN> text{};
		return ::inet_ntop(AF_INET, &address.sin_addr, text.data(), text.size()) != nullptr ? std::string{text.data()} : std::string{};
	}

	bool change_address(const std::string& interface, const std::string& ipv4, bool add) override {
		// The older ioctl cannot set a /32 in one step.
		struct {
			nlmsghdr header;
			ifaddrmsg message;
			rtattr attribute;
			in_addr address;
		} request{};
		static_assert(sizeof(request) == 32);
		if (::inet_pton(AF_INET, ipv4.c_str(), &request.address) != 1) return false;
		request.header.nlmsg_len = sizeof(request);
		request.header.nlmsg_type = add ? RTM_NEWADDR : RTM_DELADDR;
		request.header.nlmsg_flags = static_cast<__u16>(NLM_F_REQUEST | NLM_F_ACK | (add ? NLM_F_CREATE | NLM_F_REPLACE : 0));
		request.message.ifa_family = AF_INET;
		request.message.ifa_prefixlen = 32;
		request.message.ifa_scope = RT_SCOPE_LINK;
		request.message.ifa_index = index(interface);
		request.attribute.rta_type = IFA_LOCAL;
		request.attribute.rta_len = RTA_LENGTH(sizeof(in_addr));
		if (request.message.ifa_index == 0) return false;
		const Descriptor socket{::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_ROUTE)};
		sockaddr_nl kernel{};
		kernel.nl_family = AF_NETLINK;
		if (!socket || ::sendto(socket.get(), &request, sizeof(request), 0, reinterpret_cast<const sockaddr*>(&kernel), sizeof(kernel)) < 0) return false;
		// The kernel has answered before sendto() returns.
		struct {
			nlmsghdr header;
			nlmsgerr error;
			std::array<char, 512> rest;
		} reply{};
		const auto length = ::recv(socket.get(), &reply, sizeof(reply), 0);
		return length >= static_cast<ssize_t>(NLMSG_LENGTH(sizeof(nlmsgerr))) && reply.header.nlmsg_type == NLMSG_ERROR && reply.error.error == 0;
	}

	bool change_bridge(const std::string& bridge, const std::string& interface, bool member) override {
		auto request = ifreq_for(bridge);
		request.ifr_ifindex = static_cast<int>(index(interface));
		return request.ifr_ifindex != 0 && ::ioctl(control_.get(), member ? SIOCBRADDIF : SIOCBRDELIF, &request) == 0;
	}

	std::optional<int> bridge_state(const std::string& bridge, const std::string& port) override {
		const auto text = read_file("/sys/class/net/" + bridge + "/brif/" + port + "/state");
		if (!text || text->empty() || text->front() < '0' || text->front() > '9') return std::nullopt;
		return text->front() - '0';
	}

	std::optional<bool> hairpin(const std::string& bridge, const std::string& port) override {
		const auto text = read_file("/sys/class/net/" + bridge + "/brif/" + port + "/hairpin_mode");
		if (!text || text->empty()) return std::nullopt;
		return text->front() != '0';
	}

	// Not write_file(): that one replaces the file.
	bool set_hairpin(const std::string& bridge, const std::string& port, bool on) override {
		const auto path = "/sys/class/net/" + bridge + "/brif/" + port + "/hairpin_mode";
		const Descriptor file{::open(path.c_str(), O_WRONLY | O_CLOEXEC)};
		return file && ::write(file.get(), on ? "1" : "0", 1) == 1;
	}

	std::optional<std::string> read_file(const std::string& path) override {
		const Descriptor file{::open(path.c_str(), O_RDONLY | O_CLOEXEC)};
		return file ? read_all(file.get(), kMaxFile) : std::nullopt;
	}

	bool write_file(const std::string& path, std::string_view content) override {
		const auto slash = path.rfind('/');
		if (slash != std::string::npos && slash != 0) ::mkdir(path.substr(0, slash).c_str(), 0700);
		const auto temporary = path + ".new";
		::unlink(temporary.c_str());
		{
			const Descriptor file{::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
			if (!file || !write_all(file.get(), content) || ::fsync(file.get()) != 0) {
				::unlink(temporary.c_str());
				return false;
			}
		}
		if (::rename(temporary.c_str(), path.c_str()) == 0) {
			if (slash != std::string::npos && slash != 0) {
				const Descriptor parent{::open(path.substr(0, slash).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
				if (parent) ::fsync(parent.get());
			}
			return true;
		}
		::unlink(temporary.c_str());
		return false;
	}

	void remove_file(const std::string& path) override { ::unlink(path.c_str()); }

	ProcessId start(const std::vector<std::string>& arguments, std::string_view input) override {
		// Files in memory instead of pipes: they are never full, and what is in them
		// never touches the flash.
		Child child;
		const Descriptor source{::memfd_create("meshd-input", MFD_CLOEXEC)};
		child.output = Descriptor{::memfd_create("meshd-output", MFD_CLOEXEC)};
		if (!source || !child.output || !write_all(source.get(), input) || ::lseek(source.get(), 0, SEEK_SET) != 0) return 0;

		std::vector<char*> argv;
		for (const auto& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));  // posix_spawn does not change them
		argv.push_back(nullptr);

		posix_spawn_file_actions_t actions;
		posix_spawnattr_t attributes;
		if (::posix_spawn_file_actions_init(&actions) != 0) return 0;
		if (::posix_spawnattr_init(&attributes) != 0) {
			::posix_spawn_file_actions_destroy(&actions);
			return 0;
		}
		sigset_t none, all;
		::sigemptyset(&none);
		::sigfillset(&all);
		// The daemon blocks signals for its signalfd; a group of its own lets us stop
		// a script together with its children.
		bool ok{::posix_spawnattr_setsigmask(&attributes, &none) == 0 && ::posix_spawnattr_setsigdefault(&attributes, &all) == 0 &&
		        ::posix_spawnattr_setpgroup(&attributes, 0) == 0 &&
		        ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP) == 0};
		ok = ok && ::posix_spawn_file_actions_adddup2(&actions, source.get(), STDIN_FILENO) == 0 &&
		     ::posix_spawn_file_actions_adddup2(&actions, child.output.get(), STDOUT_FILENO) == 0 &&
		     ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) == 0;
		ok = ok && ::posix_spawnp(&child.pid, argv.front(), &actions, &attributes, argv.data(), environ) == 0;
		::posix_spawnattr_destroy(&attributes);
		::posix_spawn_file_actions_destroy(&actions);
		if (!ok) return 0;

		// Without it (never with our kernel) the result is found at the next tick.
		child.handle = Descriptor{static_cast<int>(::syscall(SYS_pidfd_open, child.pid, 0))};
		if (child.handle) watch(child.handle.get());
		if (++last_process_ == 0) ++last_process_;
		children_.emplace(last_process_, std::move(child));
		return last_process_;
	}

	std::optional<ProcessResult> result(ProcessId process) override {
		const auto found = children_.find(process);
		if (found == children_.end()) return ProcessResult{};
		int status{0};
		const auto pid = ::waitpid(found->second.pid, &status, WNOHANG);
		if (pid == 0 || (pid < 0 && errno == EINTR)) return std::nullopt;
		ProcessResult result;
		if (pid > 0 && WIFEXITED(status) && !found->second.stopped) result.status = WEXITSTATUS(status);
		if (::lseek(found->second.output.get(), 0, SEEK_SET) == 0)
			result.output = read_all(found->second.output.get(), kMaxOutput, true).value_or(std::string{});
		children_.erase(found);  // closing the handle takes it out of epoll
		return result;
	}

	void stop(ProcessId process) override {
		const auto found = children_.find(process);
		if (found == children_.end()) return;
		found->second.stopped = true;
		::kill(-found->second.pid, SIGKILL);
	}

	std::optional<Bytes> receive() override {
		Bytes data(kMaxMessage);
		while (true) {
			sockaddr_nl sender{};
			iovec part{data.data(), data.size()};
			msghdr message{};
			message.msg_name = &sender;
			message.msg_namelen = sizeof(sender);
			message.msg_iov = &part;
			message.msg_iovlen = 1;
			const auto count = ::recvmsg(events_.get(), &message, 0);
			if (count < 0 && errno == EINTR) continue;
			if (count < 0 && errno == ENOBUFS) return Bytes{};
			if (count <= 0) return std::nullopt;
			if (message.msg_namelen != sizeof(sender) || sender.nl_pid != 0) continue;  // not the kernel
			if ((message.msg_flags & MSG_TRUNC) != 0) return Bytes{};
			data.resize(static_cast<std::size_t>(count));
			return data;
		}
	}

	int descriptor() const override { return epoll_.get(); }

private:
	static ifreq ifreq_for(const std::string& interface) {
		ifreq request{};
		set_name(request.ifr_name, interface);
		return request;
	}

	static std::optional<std::string> read_all(int descriptor, std::size_t limit, bool truncate = false) {
		std::string out;
		std::array<char, 4096> buffer;
		while (true) {
			const auto count = ::read(descriptor, buffer.data(), buffer.size());
			if (count < 0 && errno == EINTR) continue;
			if (count < 0) return std::nullopt;
			if (count == 0) return out;
			const auto n = static_cast<std::size_t>(count);
			if (out.size() + n > limit) {
				if (!truncate) return std::nullopt;
				out.append(buffer.data(), limit - out.size());
				return out;
			}
			out.append(buffer.data(), n);
		}
	}

	// Length that the driver reports afterwards.
	std::optional<std::size_t> oid_call(const std::string& interface, std::uint16_t oid, Bytes& data) {
		if (data.size() > 0xFFFF) return std::nullopt;
		iwreq request{};
		set_name(request.ifr_name, interface);
		request.u.data.pointer = data.data();
		request.u.data.length = static_cast<__u16>(data.size());
		request.u.data.flags = oid;
		if (::ioctl(control_.get(), abi::kIoctlOid, &request) < 0) return std::nullopt;
		return request.u.data.length;
	}

	bool watch(int descriptor) {
		epoll_event event{};
		event.events = EPOLLIN;
		event.data.fd = descriptor;
		return ::epoll_ctl(epoll_.get(), EPOLL_CTL_ADD, descriptor, &event) == 0;
	}

	Descriptor control_, events_, epoll_;
	std::map<ProcessId, Child> children_;
	ProcessId last_process_{0};
};

}  // namespace
}  // namespace mesh::mtwifi

namespace mesh {

std::unique_ptr<WifiDriver> make_wifi_driver(WifiDriverOptions options) {
	auto system = std::make_unique<mtwifi::LinuxSystem>();
	if (!system->open()) {
		log(LogLevel::error, "無法開啟 Wi-Fi 驅動程式的連線：" + std::string{std::strerror(errno)});
		return nullptr;
	}
	return mtwifi::make_driver(std::move(options), std::move(system));
}

}  // namespace mesh

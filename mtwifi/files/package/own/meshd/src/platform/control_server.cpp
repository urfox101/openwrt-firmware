#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <stdexcept>

#include "platform/control_protocol.hpp"
#include "platform/control_socket.hpp"

namespace mesh::platform {
namespace {
constexpr std::size_t kMaxClients{4};
constexpr std::chrono::seconds kClientTimeout{5};
}  // namespace

ControlServer::ControlServer(EventLoop& loop, std::string path, Handler handler)
    : loop_{loop}, path_{std::move(path)}, handler_{std::move(handler)}, listener_{::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)} {
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	if (!listener_ || path_.size() >= sizeof address.sun_path) throw std::runtime_error{"control socket"};
	path_.copy(address.sun_path, sizeof address.sun_path - 1);
	::unlink(path_.c_str());
	const mode_t before{::umask(0177)};
	const int bound{::bind(listener_.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address)};
	::umask(before);
	if (bound != 0 || ::listen(listener_.get(), 4) != 0 || !loop_.add(listener_.get(), EPOLLIN, [this](std::uint32_t) { accept(); })) {
		throw std::runtime_error{"control socket"};
	}
}

ControlServer::~ControlServer() {
	for (const auto& [fd, client] : clients_) loop_.remove(fd);
	loop_.remove(listener_.get());
	::unlink(path_.c_str());
}

void ControlServer::accept() {
	UniqueFd fd{::accept4(listener_.get(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC)};
	if (!fd || clients_.size() >= kMaxClients) return;
	const int number{fd.get()};
	if (!loop_.add(number, EPOLLIN, [this, number](std::uint32_t) { serve(number); })) return;
	clients_.emplace(number, Client{std::move(fd), Clock::now() + kClientTimeout, {}, {}, 0});
}

void ControlServer::serve(int fd) {
	const auto it = clients_.find(fd);
	if (it == clients_.end()) return;
	auto& client = it->second;
	if (!(client.output.empty() ? read(client) : write(client))) drop(fd);
}

bool ControlServer::read(Client& client) {
	std::array<char, 1024> buffer;
	const ssize_t size{::recv(client.fd.get(), buffer.data(), buffer.size(), 0)};
	if (size < 0) return errno == EAGAIN || errno == EINTR;
	if (size == 0) return false;
	client.input.append(buffer.data(), static_cast<std::size_t>(size));
	const auto end = client.input.find('\n');
	if (end == std::string::npos && client.input.size() <= kMaxRequest) return true;
	client.output = end == std::string::npos ? error_reply("要求太長") : handler_(std::string_view{client.input}.substr(0, end), Clock::now());
	client.output.push_back('\n');
	return write(client);
}

bool ControlServer::write(Client& client) {
	const auto rest = std::string_view{client.output}.substr(client.sent);
	const ssize_t size{::send(client.fd.get(), rest.data(), rest.size(), MSG_NOSIGNAL)};
	if (size < 0 && errno != EAGAIN && errno != EINTR) return false;
	if (size > 0) client.sent += static_cast<std::size_t>(size);
	return client.sent < client.output.size() && loop_.modify(client.fd.get(), EPOLLOUT);
}

void ControlServer::drop(int fd) {
	loop_.remove(fd);
	clients_.erase(fd);
}

void ControlServer::tick(Time now) {
	for (auto it = clients_.begin(); it != clients_.end();) {
		const auto current = it++;
		if (now >= current->second.deadline) drop(current->first);
	}
}

}  // namespace mesh::platform

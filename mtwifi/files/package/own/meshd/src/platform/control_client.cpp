#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>

#include <array>
#include <cerrno>

#include "platform/control_socket.hpp"

namespace mesh::platform {
namespace {
constexpr std::size_t kMaxReply{1024 * 1024};
}

std::optional<std::string> control_call(const std::string& path, std::string_view line) {
	const UniqueFd fd{::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)};
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	if (!fd || path.size() >= sizeof address.sun_path) return std::nullopt;
	path.copy(address.sun_path, sizeof address.sun_path - 1);
	const timeval timeout{8, 0};
	::setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
	::setsockopt(fd.get(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
	if (::connect(fd.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) return std::nullopt;

	std::string request{line};
	request.push_back('\n');
	std::string_view rest{request};
	while (!rest.empty()) {
		const ssize_t size{::send(fd.get(), rest.data(), rest.size(), MSG_NOSIGNAL)};
		if (size < 0 && errno == EINTR) continue;
		if (size <= 0) return std::nullopt;
		rest.remove_prefix(static_cast<std::size_t>(size));
	}
	std::string reply;
	std::array<char, 4096> buffer;
	while (reply.size() <= kMaxReply) {
		const ssize_t size{::recv(fd.get(), buffer.data(), buffer.size(), 0)};
		if (size < 0 && errno == EINTR) continue;
		if (size <= 0) break;
		reply.append(buffer.data(), static_cast<std::size_t>(size));
		if (const auto end = reply.find('\n'); end != std::string::npos) return reply.substr(0, end);
	}
	return std::nullopt;
}

}  // namespace mesh::platform

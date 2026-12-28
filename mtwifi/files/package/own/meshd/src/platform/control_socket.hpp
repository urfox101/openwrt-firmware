#pragma once
// The control socket of the running daemon and the client for it.

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "mesh/platform.hpp"

namespace mesh::platform {

inline constexpr const char* kControlSocket{"/var/run/meshd.sock"};

class ControlServer {
public:
	// Gets the request line without its end, returns the reply line without one.
	using Handler = std::function<std::string(std::string_view line, Time now)>;

	// Throws std::runtime_error when the socket cannot be created.
	ControlServer(EventLoop& loop, std::string path, Handler handler);
	~ControlServer();
	ControlServer(const ControlServer&) = delete;
	ControlServer& operator=(const ControlServer&) = delete;

	void tick(Time now);  // ends clients that take too long

private:
	struct Client {
		UniqueFd fd;
		Time deadline;
		std::string input, output;
		std::size_t sent{0};
	};
	void accept();
	void serve(int fd);
	bool read(Client& client);   // false: finished
	bool write(Client& client);  // false: finished
	void drop(int fd);

	EventLoop& loop_;
	std::string path_;
	Handler handler_;
	UniqueFd listener_;
	std::map<int, Client> clients_;
};

// One request, one reply. nullopt when the daemon does not answer.
[[nodiscard]] std::optional<std::string> control_call(const std::string& path, std::string_view line);

}  // namespace mesh::platform

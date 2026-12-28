#pragma once
// The event loop and the Ethernet transport of the daemon. Linux only.

#include <sys/epoll.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "mesh/transport.hpp"
#include "mesh/types.hpp"

namespace mesh::platform {

class UniqueFd {
public:
	UniqueFd() = default;
	explicit UniqueFd(int fd) : fd_{fd} {}
	UniqueFd(UniqueFd&& other) noexcept : fd_{std::exchange(other.fd_, -1)} {}
	UniqueFd& operator=(UniqueFd&& other) noexcept {
		if (this != &other) reset(std::exchange(other.fd_, -1));
		return *this;
	}
	~UniqueFd() { reset(); }

	[[nodiscard]] int get() const { return fd_; }
	[[nodiscard]] explicit operator bool() const { return fd_ >= 0; }
	void reset(int fd = -1);

private:
	int fd_{-1};
};

// Single thread. Handlers may add and remove descriptors, also their own.
class EventLoop {
public:
	using FdHandler = std::function<void(std::uint32_t events)>;  // EPOLLIN, ...
	using TickHandler = std::function<void(Time)>;

	// Takes over the given signals from their default action. Throws std::runtime_error.
	explicit EventLoop(const std::vector<int>& signals = {});
	~EventLoop();
	EventLoop(const EventLoop&) = delete;
	EventLoop& operator=(const EventLoop&) = delete;

	// The descriptor stays the caller's: remove it before closing it.
	bool add(int fd, std::uint32_t events, FdHandler handler);
	bool modify(int fd, std::uint32_t events);
	void remove(int fd);

	void on_tick(TickHandler handler);  // every 200 ms, in the order of registration
	void on_signal(std::function<void(int)> handler) { signal_ = std::move(handler); }

	int run();  // until stop(), returns its argument
	void stop(int result);

private:
	struct Watch {
		int fd;
		FdHandler handler;
	};
	void dispatch(std::uint64_t id, std::uint32_t events);
	void read_timer();
	void read_signal();

	UniqueFd epoll_, timer_, signals_;
	std::vector<int> taken_signals_;
	std::map<std::uint64_t, std::shared_ptr<Watch>> watches_;
	std::map<int, std::uint64_t> ids_;
	std::uint64_t next_id_{1};
	std::vector<TickHandler> ticks_;
	std::function<void(int)> signal_;
	bool running_{false};
	int result_{0};
};

struct InterfaceFacts;
struct WirelessDetails;

// One packet socket per member of the LAN bridge. Frames leave a port with the
// address of that port, and the bridge as a whole with the AL MAC. Both also
// mean this device as a destination.
class BridgeTransport final : public Transport {
public:
	struct Options {
		std::string bridge{"br-lan"};
		MacAddr al_mac;
	};
	using FrameHandler = std::function<void(const Frame&, Time)>;
	using DetailsProvider = std::function<std::map<std::string, WirelessDetails>()>;

	BridgeTransport(EventLoop& loop, Options options);
	~BridgeTransport() override;

	void on_frame(FrameHandler handler) { handler_ = std::move(handler); }
	void on_details(DetailsProvider provider) { details_ = std::move(provider); }

	void refresh(Time now);
	void tick(Time now);
	// Whether a wired port came up since the last call.
	[[nodiscard]] bool take_new_cable() { return std::exchange(new_cable_, false); }

	[[nodiscard]] std::vector<Port> ports() const override { return ports_; }
	bool send(const std::string& port, const MacAddr& destination, std::uint16_t ether_type, ByteView payload) override;

private:
	struct Socket {
		UniqueFd fd;
		int index{0};
		MacAddr mac;
	};
	void open_socket(const InterfaceFacts& interface);
	void close_socket(const std::string& name);
	void receive(const std::string& name);

	EventLoop& loop_;
	Options options_;
	FrameHandler handler_;
	DetailsProvider details_;
	UniqueFd links_, bridge_socket_;
	int bridge_index_{0};
	std::set<MacAddr> own_;
	std::map<std::string, Socket> sockets_;
	std::vector<InterfaceFacts> members_;
	std::vector<Port> ports_;
	bool changed_{true};
	bool new_cable_{false};
	Time next_refresh_{};
};

}  // namespace mesh::platform

// The packets nftables hands over with "queue", by way of netlink.
#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace appguard {

struct Packet {
	std::uint16_t queue = 0;
	std::uint32_t id = 0;
	std::uint32_t mark = 0;
	std::span<const std::uint8_t> data;
};

class Queue {
public:
	Queue() = default;
	~Queue();
	Queue(const Queue &) = delete;
	Queue &operator=(const Queue &) = delete;

	bool open();
	bool bind(std::uint16_t queue);
	int fd() const { return fd_; }

	// Reads what is there. The answer is the mark the packet goes on with. False: the socket is broken.
	bool receive(const std::function<std::uint32_t(const Packet &)> &judge);

private:
	bool configure(std::uint16_t queue, std::uint16_t type, std::span<const std::uint8_t> value);
	bool accept(const Packet &packet, std::uint32_t mark);

	int fd_ = -1;
	std::uint32_t sequence_ = 0;
	std::vector<std::uint8_t> buffer_;
};

} // namespace appguard

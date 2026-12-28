#include "queue.hpp"

#include <arpa/inet.h>
#include <linux/netfilter.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netfilter/nfnetlink_queue.h>
#include <linux/netlink.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace appguard {
namespace {

constexpr std::size_t aligned(std::size_t n) { return (n + 3) & ~std::size_t{3}; }

template <typename T> std::span<const std::uint8_t> raw(const T &v) {
	return {reinterpret_cast<const std::uint8_t *>(&v), sizeof v};
}

template <typename T> bool read(std::span<const std::uint8_t> from, T &to) {
	if (from.size() < sizeof to)
		return false;
	std::memcpy(&to, from.data(), sizeof to);
	return true;
}

class Message {
public:
	Message(std::uint16_t type, std::uint16_t flags, std::uint32_t sequence, std::uint16_t queue) {
		nlmsghdr h{};
		h.nlmsg_type = static_cast<std::uint16_t>(NFNL_SUBSYS_QUEUE << 8 | type);
		h.nlmsg_flags = static_cast<std::uint16_t>(NLM_F_REQUEST | flags);
		h.nlmsg_seq = sequence;
		nfgenmsg g{};
		g.nfgen_family = AF_UNSPEC;
		g.version = NFNETLINK_V0;
		g.res_id = htons(queue);
		put(raw(h));
		put(raw(g));
	}

	void add(std::uint16_t type, std::span<const std::uint8_t> value) {
		nlattr a{};
		a.nla_type = type;
		a.nla_len = static_cast<std::uint16_t>(sizeof a + value.size());
		put(raw(a));
		put(value);
	}

	bool send(int fd) {
		const auto size = static_cast<std::uint32_t>(data_.size());
		std::memcpy(data_.data(), &size, sizeof size);
		sockaddr_nl kernel{};
		kernel.nl_family = AF_NETLINK;
		ssize_t n = 0;
		do
			n = sendto(fd, data_.data(), data_.size(), 0, reinterpret_cast<const sockaddr *>(&kernel), sizeof kernel);
		while (n < 0 && errno == EINTR);
		return n == static_cast<ssize_t>(data_.size());
	}

private:
	void put(std::span<const std::uint8_t> v) {
		data_.insert(data_.end(), v.begin(), v.end());
		data_.resize(aligned(data_.size()));
	}
	std::vector<std::uint8_t> data_;
};

} // namespace

Queue::~Queue() {
	if (fd_ >= 0)
		close(fd_);
}

bool Queue::open() {
	buffer_.resize(std::size_t{1} << 17);
	fd_ = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_NETFILTER);
	if (fd_ < 0)
		return false;
	sockaddr_nl self{};
	self.nl_family = AF_NETLINK;
	// When it gets too much, packets pass unseen instead of an error for each.
	const int size = 1 << 19, on = 1;
	setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &size, sizeof size);
	setsockopt(fd_, SOL_NETLINK, NETLINK_NO_ENOBUFS, &on, sizeof on);
	return ::bind(fd_, reinterpret_cast<const sockaddr *>(&self), sizeof self) == 0;
}

// Only used before the first packet of this queue, but others may already send theirs.
bool Queue::configure(std::uint16_t queue, std::uint16_t type, std::span<const std::uint8_t> value) {
	const std::uint32_t sequence = ++sequence_;
	Message m(NFQNL_MSG_CONFIG, NLM_F_ACK, sequence, queue);
	m.add(type, value);
	if (!m.send(fd_))
		return false;
	while (true) {
		const ssize_t n = recv(fd_, buffer_.data(), buffer_.size(), 0);
		if (n < 0 && errno == EINTR)
			continue;
		nlmsghdr h{};
		const std::span<const std::uint8_t> got(buffer_.data(), n < 0 ? 0 : static_cast<std::size_t>(n));
		if (!read(got, h))
			return false;
		if (h.nlmsg_type != NLMSG_ERROR || h.nlmsg_seq != sequence)
			continue;
		nlmsgerr e{};
		if (!read(got.subspan(sizeof h), e))
			return false;
		errno = -e.error;
		return e.error == 0;
	}
}

bool Queue::bind(std::uint16_t queue) {
	nfqnl_msg_config_cmd command{};
	command.command = NFQNL_CFG_CMD_BIND;
	nfqnl_msg_config_params params{};
	params.copy_range = htonl(0xffff);
	params.copy_mode = NFQNL_COPY_PACKET;
	const std::uint32_t length = htonl(512);
	// The mask first: before any packet is copied the queue lets everything pass when it is full.
	if (!configure(queue, NFQA_CFG_CMD, raw(command)) || !configure(queue, NFQA_CFG_QUEUE_MAXLEN, raw(length)))
		return false;
	const std::uint32_t open_when_full = htonl(NFQA_CFG_F_FAIL_OPEN);
	Message m(NFQNL_MSG_CONFIG, 0, ++sequence_, queue);
	m.add(NFQA_CFG_MASK, raw(open_when_full));
	m.add(NFQA_CFG_FLAGS, raw(open_when_full));
	return m.send(fd_) && configure(queue, NFQA_CFG_PARAMS, raw(params));
}

bool Queue::accept(const Packet &packet, std::uint32_t mark) {
	nfqnl_msg_verdict_hdr v{};
	v.verdict = htonl(NF_ACCEPT);
	v.id = htonl(packet.id);
	Message m(NFQNL_MSG_VERDICT, 0, 0, packet.queue);
	m.add(NFQA_VERDICT_HDR, raw(v));
	if (mark != packet.mark)
		m.add(NFQA_MARK, raw(static_cast<const std::uint32_t &>(htonl(mark))));
	return m.send(fd_);
}

bool Queue::receive(const std::function<std::uint32_t(const Packet &)> &judge) {
	const ssize_t n = recv(fd_, buffer_.data(), buffer_.size(), MSG_DONTWAIT);
	if (n < 0)
		return errno == EINTR || errno == EAGAIN || errno == ENOBUFS;
	std::span<const std::uint8_t> rest(buffer_.data(), static_cast<std::size_t>(n));
	nlmsghdr h{};
	while (read(rest, h) && h.nlmsg_len >= sizeof h && h.nlmsg_len <= rest.size()) {
		std::span<const std::uint8_t> body = rest.first(h.nlmsg_len).subspan(sizeof h);
		rest = rest.subspan(std::min(aligned(h.nlmsg_len), rest.size()));
		nfgenmsg g{};
		if (h.nlmsg_type != (NFNL_SUBSYS_QUEUE << 8 | NFQNL_MSG_PACKET) || !read(body, g))
			continue;
		body = body.subspan(aligned(sizeof g));
		Packet p;
		p.queue = ntohs(g.res_id);
		bool known = false;
		nlattr a{};
		while (read(body, a) && a.nla_len >= sizeof a && a.nla_len <= body.size()) {
			const auto value = body.first(a.nla_len).subspan(sizeof a);
			std::uint32_t number = 0;
			nfqnl_msg_packet_hdr head{};
			switch (a.nla_type & NLA_TYPE_MASK) {
			case NFQA_PACKET_HDR:
				if (read(value, head)) {
					p.id = ntohl(head.packet_id);
					known = true;
				}
				break;
			case NFQA_MARK:
				if (read(value, number))
					p.mark = ntohl(number);
				break;
			case NFQA_PAYLOAD:
				p.data = value;
				break;
			default:
				break;
			}
			body = body.subspan(std::min(aligned(a.nla_len), body.size()));
		}
		if (known && !accept(p, judge(p)))
			return false;
	}
	return true;
}

} // namespace appguard

#include "bt.hpp"

#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/random.h>
#include <sys/socket.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <random>
#include <set>

#include "storage.hpp"
#include "system.hpp"
#include "tracker.hpp"
#include "wire.hpp"

namespace downloads {
namespace {

using wire::Block;
using wire::kBlock;

constexpr std::size_t kPeers{50};
constexpr std::size_t kConnecting{20};
constexpr std::size_t kKnown{3000};
constexpr std::size_t kInFlight{64};  // blocks that one peer is asked for at a time
constexpr std::size_t kUnchoked{4};
constexpr std::uint32_t kMostPieces{1U << 22U};
constexpr std::size_t kMetadataPart{16384};

volatile sig_atomic_t stop{0};

struct Peer {
	enum class Stage : std::uint8_t { connecting, greeting, open };
	unsigned number{0};
	Address address;
	Fd fd;
	Stage stage{Stage::connecting};
	std::string in;
	std::string out;
	std::string bits;  // the pieces it has
	std::vector<Block> asked;
	std::deque<Block> wanted;  // by the other side
	std::string metadata;
	wire::Extensions extensions;
	std::int64_t since{0};
	std::int64_t heard{0};
	std::int64_t data{0};  // when the last block came, or we began to ask
	std::int64_t said{0};
	std::uint64_t received{0};  // in this round
	bool choked{true};          // by the other side
	bool choking{true};
	bool interested{false};
	bool curious{false};  // the other side is interested
	bool closed{false};

	[[nodiscard]] bool has(std::uint32_t piece) const { return piece / 8 < bits.size() && (static_cast<std::uint8_t>(bits[piece / 8]) >> (7 - piece % 8) & 1U) != 0; }
	void say(const std::string& text, std::int64_t now) {
		out += text;
		said = now;
	}
};

struct Known {
	std::int64_t next{0};
	int failures{0};
	bool used{false};
};

struct Partial {
	enum : std::uint8_t { kOpen, kAsked, kHere };
	std::vector<std::uint8_t> blocks;
	std::size_t here{0};
	std::set<Address> from;
};

struct Tracker {
	std::string url;
	std::int64_t next{0};
	int failures{0};
	bool answered{false};
	std::unique_ptr<Request> request;
};

// How many bytes may still go through now.
class Bucket {
public:
	explicit Bucket(unsigned kb) : rate_{std::int64_t{kb} * 1024} {}
	void refill(std::int64_t now) {
		// Small steps would be rounded away.
		if (last_ != 0 && now - last_ < 10) return;
		if (last_ != 0) left_ = std::min(rate_ + kBlock, left_ + rate_ * (now - last_) / 1000);
		last_ = now;
	}
	[[nodiscard]] bool empty() const { return rate_ != 0 && left_ <= 0; }
	void take(std::size_t bytes) { left_ -= rate_ != 0 ? static_cast<std::int64_t>(bytes) : 0; }

private:
	std::int64_t rate_;
	std::int64_t left_{0};
	std::int64_t last_{0};
};

class Client {
public:
	Client(Torrent torrent, std::string directory, const Limits& limits, int progress)
	    : torrent_{std::move(torrent)}, directory_{std::move(directory)}, local_{limits.local}, down_{limits.down_kb}, up_{limits.up_kb}, progress_{progress} {}
	int run();

private:
	bool prepare();
	void work();
	void report_now(std::string_view state);
	int give_up(std::string error);

	void trackers();
	void goodbye();
	void learn(const std::vector<Address>& addresses);
	void connect_more();
	void drop(Peer& peer, bool bad);
	void ban(const Address& address) { known_[address].failures = 1000; }

	void readable(Peer& peer);
	void writable(Peer& peer);
	void parse(Peer& peer);
	bool handle(Peer& peer, std::uint8_t id, std::string_view body);
	bool handle_extended(Peer& peer, std::string_view body);
	bool take_metadata(Peer& peer, const wire::MetadataPart& part);
	void ask_metadata(Peer& peer);
	bool take_block(Peer& peer, std::string_view body);
	void piece_complete(std::uint32_t piece);

	void interest(Peer& peer);
	void ask(Peer& peer);
	bool ask_from(Peer& peer, std::uint32_t piece, Partial& partial, bool again);
	std::optional<std::uint32_t> rarest(const Peer& peer);
	void serve(Peer& peer);
	void rechoke();

	[[nodiscard]] std::uint32_t count() const { return torrent_.info ? static_cast<std::uint32_t>(torrent_.info->pieces.size()) : 0; }
	[[nodiscard]] Block block_of(std::uint32_t piece, std::size_t index) const {
		const auto offset = static_cast<std::uint32_t>(index) * kBlock;
		return {piece, offset, std::min(kBlock, storage_->piece_length(piece) - offset)};
	}

	Torrent torrent_;
	std::string directory_;
	bool local_;
	Bucket down_;
	Bucket up_;
	int progress_;
	std::array<std::uint8_t, 20> id_{};
	std::minstd_rand random_;
	std::unique_ptr<Storage> storage_;
	std::vector<bool> done_;
	std::uint32_t pieces_done_{0};
	std::uint64_t bytes_done_{0};
	std::uint64_t received_{0};
	std::uint64_t sent_{0};
	std::map<std::uint32_t, Partial> partial_;
	std::map<Address, Known> known_;
	std::vector<std::unique_ptr<Peer>> peers_;
	std::vector<Tracker> trackers_;
	std::string error_;
	unsigned numbers_{0};
	std::int64_t now_{0};
	std::int64_t choked_at_{0};
	std::int64_t reported_at_{0};
};

void Client::report_now(std::string_view state) {
	Progress p;
	p.state = state;
	p.name = torrent_.name;
	p.size = torrent_.info ? torrent_.info->size : 0;
	p.done = bytes_done_;
	p.sent = sent_;
	p.peers = static_cast<unsigned>(std::ranges::count_if(peers_, [](const auto& peer) { return peer->stage == Peer::Stage::open; }));
	p.error = error_;
	report(progress_, p);
	reported_at_ = now_ms();
}

int Client::give_up(std::string error) {
	error_ = std::move(error);
	report_now("failed");
	return 1;
}

// Looks at what is there already, after an interruption.
bool Client::prepare() {
	storage_ = std::make_unique<Storage>(directory_, *torrent_.info);
	done_.assign(count(), false);
	if (!storage_->create()) {
		error_ = errno == EFBIG ? "A file is too large for this disk: FAT32 ends at 4 GB." : std::strerror(errno);
		return false;
	}
	for (std::uint32_t i{0}; i < count() && stop == 0; ++i) {
		if (storage_->verify(i)) {
			done_[i] = true;
			++pieces_done_;
			bytes_done_ += storage_->piece_length(i);
		}
		if (now_ms() - reported_at_ >= 2000) report_now("checking");
	}
	return true;
}

int Client::run() {
	struct sigaction action {};
	action.sa_handler = [](int) { stop = 1; };
	sigaction(SIGTERM, &action, nullptr);
	sigaction(SIGINT, &action, nullptr);
	signal(SIGPIPE, SIG_IGN);

	std::array<std::uint8_t, 12> noise{};
	if (getrandom(noise.data(), noise.size(), 0) != static_cast<ssize_t>(noise.size())) return give_up(std::strerror(errno));
	constexpr std::string_view prefix{"-DL0100-"};
	std::ranges::copy(prefix, id_.begin());
	std::ranges::copy(noise, id_.begin() + prefix.size());
	random_.seed(noise[0] | static_cast<unsigned>(noise[1]) << 8U | static_cast<unsigned>(noise[2]) << 16U);

	for (const auto& url : torrent_.trackers) trackers_.push_back({url, 0, 0, false, nullptr});
	if (trackers_.empty()) return give_up("No tracker is named, so nobody can be found.");
	if (torrent_.info && !prepare()) return give_up(error_);
	while (stop == 0 && error_.empty() && (!torrent_.info || pieces_done_ < count())) work();
	if (!error_.empty()) return give_up(error_);
	const bool complete{torrent_.info && pieces_done_ == count()};
	if (complete && !storage_->sync()) return give_up(std::strerror(errno));
	report_now(complete ? "done" : "active");
	goodbye();
	return complete ? 0 : 2;
}

void Client::work() {
	now_ = now_ms();
	trackers();
	connect_more();
	down_.refill(now_);
	up_.refill(now_);
	if (now_ - choked_at_ >= 10'000) rechoke();
	if (now_ - reported_at_ >= 2000) report_now(torrent_.info ? "active" : "metadata");

	std::vector<pollfd> wait;
	for (auto& peer : peers_) {
		if (peer->stage == Peer::Stage::open) {
			if (now_ - peer->said > 90'000) peer->say(std::string(4, '\0'), now_);
			ask(*peer);
			serve(*peer);
		}
		short events{0};
		if (peer->stage != Peer::Stage::connecting && !down_.empty()) events |= POLLIN;
		if (peer->stage == Peer::Stage::connecting || !peer->out.empty()) events |= POLLOUT;
		wait.push_back({peer->fd.get(), events, 0});
	}
	const auto first_tracker = wait.size();
	std::vector<Tracker*> asked;
	for (auto& tracker : trackers_) {
		if (!tracker.request) continue;
		asked.push_back(&tracker);
		wait.push_back({tracker.request->fd(), POLLIN, 0});
	}
	const bool held{down_.empty() || up_.empty()};
	if (poll(wait.data(), wait.size(), held ? 50 : 500) < 0) return;

	now_ = now_ms();
	for (std::size_t i{0}; i < first_tracker; ++i) {
		auto& peer = *peers_[i];
		if (!peer.closed && (wait[i].revents & POLLOUT) != 0) writable(peer);
		if (!peer.closed && (wait[i].revents & POLLIN) != 0 && !down_.empty()) readable(peer);
		if (!peer.closed && (wait[i].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 && (wait[i].revents & POLLIN) == 0) drop(peer, true);
		const auto silent = now_ - peer.heard;
		if (!peer.closed && (silent > (peer.stage == Peer::Stage::open ? 150'000 : 15'000) || (!peer.asked.empty() && now_ - peer.data > 60'000 && !down_.empty()))) drop(peer, true);
	}
	std::erase_if(peers_, [](const auto& peer) { return peer->closed; });
	for (std::size_t i{0}; i < asked.size(); ++i) {
		auto& tracker = *asked[i];
		if (wait[first_tracker + i].revents == 0 || !tracker.request->read()) continue;
		const auto answer = tracker.request->result();
		tracker.request.reset();
		if (answer) {
			tracker.failures = 0;
			tracker.answered = true;
			// Sooner when nobody is there.
			tracker.next = now_ + 1000 * std::int64_t{peers_.empty() && answer->peers.empty() ? std::min(answer->interval, 300) : answer->interval};
			learn(answer->peers);
		} else {
			tracker.next = now_ + 30'000 * (std::int64_t{1} << std::min(tracker.failures++, 6));
		}
	}
}

void Client::trackers() {
	auto running = std::ranges::count_if(trackers_, [](const auto& t) { return t.request != nullptr; });
	for (auto& tracker : trackers_) {
		if (running >= 5) break;
		if (tracker.request || now_ < tracker.next) continue;
		const std::uint64_t left{torrent_.info ? torrent_.info->size - bytes_done_ : 1};
		tracker.request = std::make_unique<Request>(
		    tracker.url, Announce{torrent_.hash, id_, received_, sent_, left, tracker.answered ? Announce::Event::none : Announce::Event::started});
		++running;
	}
}

// Tells the trackers that we are gone, but does not wait long for them.
void Client::goodbye() {
	peers_.clear();
	const std::uint64_t left{torrent_.info ? torrent_.info->size - bytes_done_ : 1};
	std::vector<std::unique_ptr<Request>> requests;
	for (auto& tracker : trackers_) {
		tracker.request.reset();
		if (tracker.answered && requests.size() < 5) {
			requests.push_back(std::make_unique<Request>(tracker.url, Announce{torrent_.hash, id_, received_, sent_, left, Announce::Event::stopped}));
		}
	}
	const auto end = now_ms() + 3000;
	while (!requests.empty() && now_ms() < end) {
		pollfd wait{requests.back()->fd(), POLLIN, 0};
		if (poll(&wait, 1, 200) > 0 && requests.back()->read()) requests.pop_back();
	}
}

void Client::learn(const std::vector<Address>& addresses) {
	for (const auto& address : addresses) {
		if (known_.size() >= kKnown) return;
		if (is_public(address) || (local_ && address.port != 0)) known_.try_emplace(address);
	}
}

void Client::connect_more() {
	auto connecting = static_cast<std::size_t>(std::ranges::count_if(peers_, [](const auto& p) { return p->stage != Peer::Stage::open; }));
	for (auto& [address, known] : known_) {
		if (peers_.size() >= kPeers || connecting >= kConnecting) return;
		if (known.used || known.failures >= 5 || now_ < known.next) continue;
		auto peer = std::make_unique<Peer>();
		peer->fd.reset(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
		if (!peer->fd) return;
		sockaddr_in to{};
		to.sin_family = AF_INET;
		to.sin_port = htons(address.port);
		std::memcpy(&to.sin_addr, address.ip.data(), address.ip.size());
		if (connect(peer->fd.get(), reinterpret_cast<const sockaddr*>(&to), sizeof to) != 0 && errno != EINPROGRESS) {
			known.next = now_ + 60'000;
			++known.failures;
			continue;
		}
		known.used = true;
		peer->number = ++numbers_;
		peer->address = address;
		peer->since = peer->heard = peer->said = now_;
		peers_.push_back(std::move(peer));
		++connecting;
	}
}

// The peer itself is removed later, because it can be in use right now.
void Client::drop(Peer& peer, bool bad) {
	if (peer.closed) return;
	peer.closed = true;
	peer.fd.reset();
	auto& known = known_[peer.address];
	known.used = false;
	known.failures = bad && peer.received == 0 ? known.failures + 1 : std::min(known.failures, 1);
	known.next = now_ + 30'000 * std::max(1, std::min(known.failures, 20));
	for (const auto& block : std::exchange(peer.asked, {})) {
		const auto partial = partial_.find(block.piece);
		if (partial == partial_.end()) continue;
		auto& state = partial->second.blocks[block.offset / kBlock];
		if (state == Partial::kAsked) state = Partial::kOpen;
	}
}

void Client::writable(Peer& peer) {
	if (peer.stage == Peer::Stage::connecting) {
		int error{0};
		socklen_t size{sizeof error};
		if (getsockopt(peer.fd.get(), SOL_SOCKET, SO_ERROR, &error, &size) != 0 || error != 0) return drop(peer, true);
		peer.stage = Peer::Stage::greeting;
		peer.heard = now_;
		peer.say(wire::handshake(torrent_.hash, id_), now_);
	}
	if (peer.out.empty()) return;
	const auto n = send(peer.fd.get(), peer.out.data(), peer.out.size(), MSG_NOSIGNAL);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
	if (n <= 0) return drop(peer, true);
	peer.out.erase(0, static_cast<std::size_t>(n));
}

void Client::readable(Peer& peer) {
	char part[65536];
	const auto n = recv(peer.fd.get(), part, sizeof part, 0);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
	if (n <= 0) return drop(peer, true);
	down_.take(static_cast<std::size_t>(n));
	peer.heard = now_;
	peer.in.append(part, static_cast<std::size_t>(n));
	parse(peer);
}

void Client::parse(Peer& peer) {
	std::size_t at{0};
	if (peer.stage == Peer::Stage::greeting) {
		if (peer.in.size() < wire::kHandshake) return;
		const auto hello = wire::parse_handshake(peer.in);
		if (!hello || hello->hash != torrent_.hash || hello->id == id_) {
			ban(peer.address);
			return drop(peer, true);
		}
		at = wire::kHandshake;
		peer.stage = Peer::Stage::open;
		if (hello->extended) peer.say(wire::extended_handshake(!torrent_.info || !torrent_.info->closed), now_);
		if (pieces_done_ > 0) {
			std::string bits((count() + 7) / 8, '\0');
			for (std::uint32_t i{0}; i < count(); ++i) {
				if (done_[i]) bits[i / 8] = static_cast<char>(static_cast<std::uint8_t>(bits[i / 8]) | 0x80U >> i % 8);
			}
			peer.say(wire::message(wire::kBitfield, bits), now_);
		}
	}
	while (peer.in.size() - at >= 4) {
		const auto size = wire::get32(peer.in, at);
		if (size > wire::kLongest) return drop(peer, true);
		if (peer.in.size() - at - 4 < size) break;
		const std::string_view text{std::string_view{peer.in}.substr(at + 4, size)};
		at += 4 + size;
		if (size == 0) continue;
		if (!handle(peer, static_cast<std::uint8_t>(text[0]), text.substr(1))) return drop(peer, true);
		if (peer.closed) return;
	}
	peer.in.erase(0, at);
}

bool Client::handle(Peer& peer, std::uint8_t id, std::string_view body) {
	switch (id) {
	case wire::kChoke:
		peer.choked = true;
		// What was asked for does not come any more.
		for (const auto& block : std::exchange(peer.asked, {})) {
			if (const auto p = partial_.find(block.piece); p != partial_.end() && p->second.blocks[block.offset / kBlock] == Partial::kAsked) {
				p->second.blocks[block.offset / kBlock] = Partial::kOpen;
			}
		}
		return true;
	case wire::kUnchoke:
		peer.choked = false;
		return true;
	case wire::kInterested:
		peer.curious = true;
		return true;
	case wire::kNotInterested:
		peer.curious = false;
		return true;
	case wire::kHave: {
		if (body.size() != 4) return false;
		const auto piece = wire::get32(body, 0);
		if (piece >= (torrent_.info ? count() : kMostPieces)) return false;
		if (peer.bits.size() <= piece / 8) peer.bits.resize(piece / 8 + 1, '\0');
		peer.bits[piece / 8] = static_cast<char>(static_cast<std::uint8_t>(peer.bits[piece / 8]) | 0x80U >> piece % 8);
		interest(peer);
		return true;
	}
	case wire::kBitfield:
		if (body.size() > kMostPieces / 8 || (torrent_.info && body.size() != (count() + 7) / 8)) return false;
		peer.bits = body;
		interest(peer);
		return true;
	case wire::kRequest: {
		const auto block = wire::parse_request(body);
		if (!block || !torrent_.info || block->piece >= count() || block->length == 0 || block->length > 131072) return false;
		const auto length = storage_->piece_length(block->piece);
		if (block->offset > length || block->length > length - block->offset) return false;
		if (!peer.choking && done_[block->piece] && peer.wanted.size() < 250) peer.wanted.push_back(*block);
		return true;
	}
	case wire::kCancel:
		if (const auto block = wire::parse_request(body)) std::erase(peer.wanted, *block);
		return true;
	case wire::kPiece:
		return take_block(peer, body);
	case wire::kExtended:
		return handle_extended(peer, body);
	default:
		return true;
	}
}

bool Client::handle_extended(Peer& peer, std::string_view body) {
	if (body.empty()) return false;
	const auto id = static_cast<std::uint8_t>(body[0]);
	body.remove_prefix(1);
	if (id == 0) {
		const auto extensions = wire::parse_extensions(body);
		if (!extensions) return false;
		peer.extensions = *extensions;
		ask_metadata(peer);
	} else if (id == wire::kOurMetadata) {
		const auto part = wire::parse_metadata(body);
		if (!part) return false;
		if (part->type == 0 && peer.extensions.metadata != 0 && peer.out.size() < 65536) {
			peer.say(wire::metadata_message(peer.extensions.metadata, 2, static_cast<std::uint32_t>(part->piece)), now_);
		}
		if (part->type == 1) return take_metadata(peer, *part);
	} else if (id == wire::kOurPeers && !(torrent_.info && torrent_.info->closed)) {
		learn(wire::parse_peers(body));
	}
	return true;
}

// Every peer is asked for all of it, one part after the other: so nobody can spoil what another one sent.
void Client::ask_metadata(Peer& peer) {
	if (torrent_.info || peer.extensions.metadata == 0 || peer.metadata.size() >= peer.extensions.metadata_size) return;
	peer.say(wire::metadata_message(peer.extensions.metadata, 0, static_cast<std::uint32_t>(peer.metadata.size() / kMetadataPart)), now_);
}

bool Client::take_metadata(Peer& peer, const wire::MetadataPart& part) {
	if (torrent_.info) return true;
	const std::size_t size{peer.extensions.metadata_size};
	const auto at = peer.metadata.size();
	if (at >= size || part.piece != static_cast<std::int64_t>(at / kMetadataPart) || part.data.size() != std::min(kMetadataPart, size - at)) return false;
	peer.metadata += part.data;
	if (peer.metadata.size() < size) {
		ask_metadata(peer);
		return true;
	}
	const auto text = std::exchange(peer.metadata, {});
	if (sha1({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}) != torrent_.hash) {
		ban(peer.address);
		return false;
	}
	torrent_.info = parse_info(text);
	if (!torrent_.info) {
		error_ = "The torrent describes files that make no sense.";
		return true;
	}
	torrent_.name = torrent_.info->name;
	if (!prepare()) return true;
	now_ = now_ms();
	for (auto& other : peers_) {
		other->metadata.clear();
		other->heard = now_;
		if (other->bits.size() > (count() + 7) / 8) other->bits.clear();
		if (!other->closed && other->stage == Peer::Stage::open) interest(*other);
	}
	return true;
}

void Client::interest(Peer& peer) {
	if (!torrent_.info || peer.interested) return;
	for (std::uint32_t i{0}; i < count(); ++i) {
		if (done_[i] || !peer.has(i)) continue;
		peer.interested = true;
		peer.say(wire::message(wire::kInterested), now_);
		return;
	}
}

std::optional<std::uint32_t> Client::rarest(const Peer& peer) {
	// Not all of them are compared: that would take long with many pieces, and a good one is enough.
	std::optional<std::uint32_t> best;
	std::size_t best_count{kPeers + 1};
	const auto start = static_cast<std::uint32_t>(random_() % count());
	unsigned compared{0};
	for (std::uint32_t i{0}; i < count() && compared < 64; ++i) {
		const auto piece = static_cast<std::uint32_t>((std::uint64_t{start} + i) % count());
		if (done_[piece] || !peer.has(piece) || partial_.contains(piece)) continue;
		++compared;
		const auto owners = static_cast<std::size_t>(std::ranges::count_if(peers_, [&](const auto& other) { return other->has(piece); }));
		if (owners < best_count) {
			best = piece;
			best_count = owners;
		}
	}
	return best;
}

bool Client::ask_from(Peer& peer, std::uint32_t piece, Partial& partial, bool again) {
	for (std::size_t i{0}; i < partial.blocks.size() && peer.asked.size() < kInFlight; ++i) {
		if (partial.blocks[i] != (again ? Partial::kAsked : Partial::kOpen)) continue;
		const auto block = block_of(piece, i);
		if (again && std::ranges::contains(peer.asked, block)) continue;
		if (peer.asked.empty()) peer.data = now_;
		partial.blocks[i] = Partial::kAsked;
		peer.asked.push_back(block);
		peer.say(wire::request(wire::kRequest, block), now_);
	}
	return peer.asked.size() >= kInFlight;
}

void Client::ask(Peer& peer) {
	// In larger portions, which needs less looking around.
	if (!torrent_.info || peer.choked || !peer.interested || peer.asked.size() > kInFlight / 2) return;
	for (auto& [piece, partial] : partial_) {
		if (peer.has(piece) && ask_from(peer, piece, partial, false)) return;
	}
	while (const auto piece = rarest(peer)) {
		auto& partial = partial_[*piece];
		partial.blocks.assign((storage_->piece_length(*piece) + kBlock - 1) / kBlock, Partial::kOpen);
		if (ask_from(peer, *piece, partial, false)) return;
	}
	// At the end everybody is asked for the rest, so a slow one does not hold it up.
	if (peer.asked.empty() && pieces_done_ + partial_.size() == count()) {
		for (auto& [piece, partial] : partial_) {
			if (peer.has(piece) && ask_from(peer, piece, partial, true)) return;
		}
	}
}

bool Client::take_block(Peer& peer, std::string_view body) {
	if (body.size() < 9 || !torrent_.info) return false;
	const Block block{wire::get32(body, 0), wire::get32(body, 4), static_cast<std::uint32_t>(body.size() - 8)};
	// Late after a choke, or never asked for.
	if (std::erase(peer.asked, block) == 0) return true;
	peer.data = now_;
	peer.received += block.length;
	received_ += block.length;
	known_[peer.address].failures = 0;
	const auto found = partial_.find(block.piece);
	if (found == partial_.end()) return true;
	auto& partial = found->second;
	auto& state = partial.blocks[block.offset / kBlock];
	if (state == Partial::kHere) return true;
	const auto data = body.substr(8);
	if (!storage_->write(std::uint64_t{block.piece} * torrent_.info->piece_size + block.offset, {reinterpret_cast<const std::uint8_t*>(data.data()), data.size()})) {
		error_ = std::strerror(errno);
		return true;
	}
	state = Partial::kHere;
	++partial.here;
	partial.from.insert(peer.address);
	for (auto& other : peers_) {
		if (other.get() != &peer && std::erase(other->asked, block) != 0) other->say(wire::request(wire::kCancel, block), now_);
	}
	if (partial.here == partial.blocks.size()) piece_complete(block.piece);
	return true;
}

void Client::piece_complete(std::uint32_t piece) {
	const auto from = std::move(partial_[piece].from);
	partial_.erase(piece);
	if (!storage_->verify(piece)) {
		// From a single one: that one is to blame. Otherwise each of them a little.
		for (const auto& address : from) {
			auto& known = known_[address];
			known.failures = from.size() == 1 ? 1000 : known.failures + 2;
			if (known.failures < 5) continue;
			for (auto& peer : peers_) {
				if (peer->address == address) drop(*peer, true);
			}
			ban(address);
		}
		return;
	}
	done_[piece] = true;
	++pieces_done_;
	bytes_done_ += storage_->piece_length(piece);
	for (auto& peer : peers_) {
		if (peer->stage == Peer::Stage::open && !peer->closed) peer->say(wire::have(piece), now_);
	}
}

void Client::serve(Peer& peer) {
	while (!peer.wanted.empty() && !peer.choking && !up_.empty() && peer.out.size() < 256 * 1024) {
		const auto block = peer.wanted.front();
		peer.wanted.pop_front();
		std::string body(8 + block.length, '\0');
		for (unsigned i{0}; i < 4; ++i) {
			body[i] = static_cast<char>(block.piece >> (24 - 8 * i) & 255U);
			body[4 + i] = static_cast<char>(block.offset >> (24 - 8 * i) & 255U);
		}
		if (!storage_->read(std::uint64_t{block.piece} * torrent_.info->piece_size + block.offset, {reinterpret_cast<std::uint8_t*>(&body[8]), block.length})) return;
		peer.say(wire::message(wire::kPiece, body), now_);
		up_.take(block.length);
		sent_ += block.length;
	}
}

// Those who give the most get something back, and one by chance.
void Client::rechoke() {
	choked_at_ = now_;
	std::vector<Peer*> order;
	for (auto& peer : peers_) {
		if (peer->stage == Peer::Stage::open && peer->curious) order.push_back(peer.get());
	}
	std::ranges::shuffle(order, random_);
	if (order.size() > 1) std::ranges::stable_sort(order.begin() + 1, order.end(), std::ranges::greater{}, &Peer::received);
	if (order.size() > kUnchoked) order.resize(kUnchoked);
	for (auto& peer : peers_) {
		peer->received = 0;
		if (peer->stage != Peer::Stage::open) continue;
		const bool choke{!std::ranges::contains(order, peer.get())};
		if (choke == peer->choking) continue;
		peer->choking = choke;
		if (choke) peer->wanted.clear();
		peer->say(wire::message(choke ? wire::kChoke : wire::kUnchoke), now_);
	}
}

}  // namespace

int run_torrent(Torrent torrent, const std::string& directory, const Limits& limits, int progress) {
	return Client{std::move(torrent), directory, limits, progress}.run();
}

}  // namespace downloads

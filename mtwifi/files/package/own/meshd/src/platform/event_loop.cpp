#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <csignal>
#include <stdexcept>

#include "mesh/platform.hpp"

namespace mesh::platform {
namespace {
constexpr std::uint64_t kTimerId{0};
constexpr long kTickNanoseconds{200'000'000};

sigset_t signal_set(const std::vector<int>& signals) {
	sigset_t set;
	sigemptyset(&set);
	for (const int signal : signals) sigaddset(&set, signal);
	return set;
}
}  // namespace

void UniqueFd::reset(int fd) {
	if (fd_ >= 0) ::close(fd_);
	fd_ = fd;
}

EventLoop::EventLoop(const std::vector<int>& signals)
    : epoll_{::epoll_create1(EPOLL_CLOEXEC)}, timer_{::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC)}, taken_signals_{signals} {
	itimerspec interval{};
	interval.it_interval.tv_nsec = kTickNanoseconds;
	interval.it_value.tv_nsec = kTickNanoseconds;
	epoll_event event{};
	event.events = EPOLLIN;
	event.data.u64 = kTimerId;
	if (!epoll_ || !timer_ || ::timerfd_settime(timer_.get(), 0, &interval, nullptr) != 0 ||
	    ::epoll_ctl(epoll_.get(), EPOLL_CTL_ADD, timer_.get(), &event) != 0) {
		throw std::runtime_error{"event loop"};
	}
	if (signals.empty()) return;
	const sigset_t set{signal_set(signals)};
	::sigprocmask(SIG_BLOCK, &set, nullptr);
	signals_.reset(::signalfd(-1, &set, SFD_NONBLOCK | SFD_CLOEXEC));
	if (!signals_ || !add(signals_.get(), EPOLLIN, [this](std::uint32_t) { read_signal(); })) {
		::sigprocmask(SIG_UNBLOCK, &set, nullptr);
		throw std::runtime_error{"signalfd"};
	}
}

EventLoop::~EventLoop() {
	if (taken_signals_.empty()) return;
	const sigset_t set{signal_set(taken_signals_)};
	::sigprocmask(SIG_UNBLOCK, &set, nullptr);
}

bool EventLoop::add(int fd, std::uint32_t events, FdHandler handler) {
	if (fd < 0 || ids_.contains(fd)) return false;
	epoll_event event{};
	event.events = events;
	event.data.u64 = next_id_;
	if (::epoll_ctl(epoll_.get(), EPOLL_CTL_ADD, fd, &event) != 0) return false;
	watches_.emplace(next_id_, std::make_shared<Watch>(Watch{fd, std::move(handler)}));
	ids_.emplace(fd, next_id_++);
	return true;
}

bool EventLoop::modify(int fd, std::uint32_t events) {
	const auto id = ids_.find(fd);
	if (id == ids_.end()) return false;
	epoll_event event{};
	event.events = events;
	event.data.u64 = id->second;
	return ::epoll_ctl(epoll_.get(), EPOLL_CTL_MOD, fd, &event) == 0;
}

void EventLoop::remove(int fd) {
	const auto id = ids_.find(fd);
	if (id == ids_.end()) return;
	::epoll_ctl(epoll_.get(), EPOLL_CTL_DEL, fd, nullptr);
	watches_.erase(id->second);
	ids_.erase(id);
}

void EventLoop::on_tick(TickHandler handler) { ticks_.push_back(std::move(handler)); }

int EventLoop::run() {
	running_ = true;
	std::array<epoll_event, 32> events{};
	while (running_) {
		const int count{::epoll_wait(epoll_.get(), events.data(), static_cast<int>(events.size()), -1)};
		if (count < 0) {
			if (errno == EINTR) continue;
			throw std::runtime_error{"epoll_wait"};
		}
		for (std::size_t i{0}; running_ && i < static_cast<std::size_t>(count); ++i) dispatch(events[i].data.u64, events[i].events);
	}
	return result_;
}

void EventLoop::stop(int result) {
	running_ = false;
	result_ = result;
}

void EventLoop::dispatch(std::uint64_t id, std::uint32_t events) {
	if (id == kTimerId) {
		read_timer();
		return;
	}
	// An earlier handler of this round may have removed it. The copy keeps a
	// handler alive that removes itself.
	const auto it = watches_.find(id);
	if (it == watches_.end()) return;
	const auto watch = it->second;
	watch->handler(events);
}

void EventLoop::read_timer() {
	std::uint64_t expirations{0};
	if (::read(timer_.get(), &expirations, sizeof expirations) != static_cast<ssize_t>(sizeof expirations)) return;
	for (std::size_t i{0}; running_ && i < ticks_.size(); ++i) ticks_[i](Clock::now());
}

void EventLoop::read_signal() {
	signalfd_siginfo info{};
	while (::read(signals_.get(), &info, sizeof info) == static_cast<ssize_t>(sizeof info)) {
		if (signal_) signal_(static_cast<int>(info.ssi_signo));
	}
}

}  // namespace mesh::platform

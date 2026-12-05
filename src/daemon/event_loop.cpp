#include "daemon/event_loop.hpp"

#include <array>
#include <csignal>
#include <stdexcept>

#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>

namespace chess::daemon {

namespace {

// epoll hands back the 64-bit `data` we registered. We store the fd *and* a
// generation number: if a handler closes fd 7 and a new connection reuses
// fd 7 in the same batch, a stale event still queued for the old fd 7 must
// not be delivered to the new connection.
std::uint64_t pack(int fd, std::uint32_t generation) {
    return (static_cast<std::uint64_t>(generation) << 32) | static_cast<std::uint32_t>(fd);
}
int unpack_fd(std::uint64_t data) { return static_cast<int>(data & 0xffffffffu); }
std::uint32_t unpack_generation(std::uint64_t data) { return static_cast<std::uint32_t>(data >> 32); }

}  // namespace

EventLoop::EventLoop() : epoll_(epoll_create1(EPOLL_CLOEXEC)) {
    if (!epoll_) throw_errno("epoll_create1");
}

void EventLoop::add(int fd, std::uint32_t events, Handler handler) {
    const std::uint32_t gen = next_generation_++;
    epoll_event ev{};
    ev.events = events;
    ev.data.u64 = pack(fd, gen);
    if (epoll_ctl(epoll_.get(), EPOLL_CTL_ADD, fd, &ev) != 0) throw_errno("epoll_ctl(ADD)");
    handlers_[fd] = Entry{gen, std::make_shared<Handler>(std::move(handler))};
}

void EventLoop::modify(int fd, std::uint32_t events) {
    const auto it = handlers_.find(fd);
    if (it == handlers_.end()) throw std::logic_error("EventLoop::modify: fd is not registered");
    epoll_event ev{};
    ev.events = events;
    ev.data.u64 = pack(fd, it->second.generation);
    if (epoll_ctl(epoll_.get(), EPOLL_CTL_MOD, fd, &ev) != 0) throw_errno("epoll_ctl(MOD)");
}

void EventLoop::remove(int fd) {
    if (handlers_.erase(fd) == 0) return;
    // Closing an fd removes it from epoll too, but only once *every* duplicate
    // of it (dup, fork) is closed. Removing explicitly is always right.
    epoll_ctl(epoll_.get(), EPOLL_CTL_DEL, fd, nullptr);
}

int EventLoop::run_once(std::chrono::milliseconds timeout) {
    // BEGIN SOLUTION(track6): epoll_wait (retry on EINTR), then call each ready fd's handler; skip stale events (fd removed or reused).
    std::array<epoll_event, 64> events{};
    int n = 0;
    do {
        n = epoll_wait(epoll_.get(), events.data(), static_cast<int>(events.size()), static_cast<int>(timeout.count()));
    } while (n < 0 && errno == EINTR);  // a signal handler ran (e.g. under a debugger): just wait again
    if (n < 0) throw_errno("epoll_wait");

    int called = 0;
    for (int i = 0; i < n; ++i) {
        const int fd = unpack_fd(events[static_cast<std::size_t>(i)].data.u64);
        const auto it = handlers_.find(fd);
        // Removed by an earlier handler in this batch, or removed and re-added
        // (a new connection that reused the number): not for this handler.
        if (it == handlers_.end() || it->second.generation != unpack_generation(events[static_cast<std::size_t>(i)].data.u64)) {
            continue;
        }
        // Keep the handler alive while it runs: it may remove() itself.
        const std::shared_ptr<Handler> handler = it->second.handler;
        (*handler)(events[static_cast<std::size_t>(i)].events);
        ++called;
    }
    return called;
    // STUB (void)timeout; (void)unpack_fd; (void)unpack_generation;
    // STUB throw std::logic_error("TODO(track6): EventLoop::run_once");
    // END SOLUTION
}

void EventLoop::run() {
    running_ = true;
    while (running_) run_once();
}

// ---- signalfd -------------------------------------------------------------

UniqueFd make_signalfd(std::initializer_list<int> signals) {
    // BEGIN SOLUTION(track6): Block the signals (so they stay pending instead of running a handler or killing us), then create a non-blocking, close-on-exec signalfd for them.
    sigset_t mask;
    sigemptyset(&mask);
    for (int s : signals) sigaddset(&mask, s);
    // pthread_sigmask, not sigprocmask: the latter is unspecified in threaded programs.
    if (const int rc = pthread_sigmask(SIG_BLOCK, &mask, nullptr); rc != 0) throw_errno("pthread_sigmask", rc);
    UniqueFd fd(signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC));
    if (!fd) throw_errno("signalfd");
    return fd;
    // STUB (void)signals;
    // STUB throw std::logic_error("TODO(track6): make_signalfd");
    // END SOLUTION
}

std::optional<int> read_signal(int signal_fd) {
    signalfd_siginfo info{};
    for (;;) {
        const ssize_t n = ::read(signal_fd, &info, sizeof(info));
        if (n == static_cast<ssize_t>(sizeof(info))) return static_cast<int>(info.ssi_signo);
        if (n < 0 && errno == EINTR) continue;
        return std::nullopt;  // EAGAIN: nothing pending
    }
}

// ---- timerfd --------------------------------------------------------------

UniqueFd make_timerfd() {
    UniqueFd fd(timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC));
    if (!fd) throw_errno("timerfd_create");
    return fd;
}

namespace {
timespec to_timespec(std::chrono::milliseconds ms) {
    const auto s = std::chrono::duration_cast<std::chrono::seconds>(ms);
    return {static_cast<time_t>(s.count()), static_cast<long>((ms - s).count() * 1'000'000)};
}
}  // namespace

void arm_timer(int timer_fd, std::chrono::milliseconds first, std::chrono::milliseconds interval) {
    itimerspec spec{};
    spec.it_value = to_timespec(first);  // all zero: disarm
    spec.it_interval = to_timespec(interval);
    if (timerfd_settime(timer_fd, 0, &spec, nullptr) != 0) throw_errno("timerfd_settime");
}

std::uint64_t read_timer(int timer_fd) {
    std::uint64_t expirations = 0;
    const ssize_t n = ::read(timer_fd, &expirations, sizeof(expirations));
    return n == static_cast<ssize_t>(sizeof(expirations)) ? expirations : 0;
}

// ---- eventfd --------------------------------------------------------------

UniqueFd make_eventfd() {
    UniqueFd fd(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
    if (!fd) throw_errno("eventfd");
    return fd;
}

void signal_eventfd(int event_fd) {
    const std::uint64_t one = 1;
    // Only fails if the counter would overflow (2^64 - 2): the loop is
    // already awake in that case, so ignoring the error is correct.
    const ssize_t n = ::write(event_fd, &one, sizeof(one));
    (void)n;
}

std::uint64_t drain_eventfd(int event_fd) {
    std::uint64_t value = 0;
    const ssize_t n = ::read(event_fd, &value, sizeof(value));
    return n == static_cast<ssize_t>(sizeof(value)) ? value : 0;
}

}  // namespace chess::daemon

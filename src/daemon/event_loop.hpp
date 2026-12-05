#pragma once
// A single-threaded event loop on epoll, plus the "everything is a file
// descriptor" helpers that let one epoll_wait() wait for all of them:
//
//   sockets      readable / writable                    (accept, read, write)
//   signalfd     a blocked signal is pending             (SIGTERM -> shutdown)
//   timerfd      a timer expired                         (idle timeouts, drain deadline)
//   eventfd      another thread wants our attention      (engine results)
//   pidfd        a child process exited                  (supervisor)
//
// This is what Asio's epoll_reactor does underneath (track 5).
//
// Level- vs edge-triggered:
//   level (default): epoll_wait reports the fd as long as it is ready. Read
//                    once per wakeup if you like; you'll be told again.
//   edge (EPOLLET):  reported only when it *becomes* ready (new data). You
//                    must read until EAGAIN, or the rest waits forever.

#include <chrono>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <unordered_map>

#include <sys/epoll.h>

#include "daemon/fd.hpp"

namespace chess::daemon {

class EventLoop {
public:
    using Handler = std::function<void(std::uint32_t events)>;

    EventLoop();  // epoll_create1(EPOLL_CLOEXEC); throws std::system_error
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    // Watch `fd` for `events` (EPOLLIN, EPOLLOUT, EPOLLET, ...). The loop does
    // not own the fd. Call remove() *before* closing it.
    void add(int fd, std::uint32_t events, Handler handler);
    void modify(int fd, std::uint32_t events);
    void remove(int fd);
    bool watching(int fd) const { return handlers_.contains(fd); }

    // Waits up to `timeout` (-1: forever) and dispatches what is ready.
    // Returns the number of handlers called.
    int run_once(std::chrono::milliseconds timeout = std::chrono::milliseconds(-1));
    // run_once() until stop() is called (from a handler).
    void run();
    void stop() { running_ = false; }

private:
    struct Entry {
        std::uint32_t generation;
        std::shared_ptr<Handler> handler;
    };
    UniqueFd epoll_;
    std::unordered_map<int, Entry> handlers_;
    std::uint32_t next_generation_ = 1;
    bool running_ = false;
};

// ---- signalfd -------------------------------------------------------------
// Blocks `signals` in the calling thread (do it in main() before starting any
// thread: threads inherit the mask) and returns a non-blocking signalfd that
// becomes readable when one of them is pending.
UniqueFd make_signalfd(std::initializer_list<int> signals);
// Reads one pending signal number, or nullopt if none (EAGAIN).
std::optional<int> read_signal(int signal_fd);

// ---- timerfd --------------------------------------------------------------
UniqueFd make_timerfd();  // CLOCK_MONOTONIC: immune to wall-clock jumps
// First expiry after `first`, then every `interval` (0: one-shot). first == 0 disarms.
void arm_timer(int timer_fd, std::chrono::milliseconds first, std::chrono::milliseconds interval = {});
std::uint64_t read_timer(int timer_fd);  // expirations since last read (0 if none)

// ---- eventfd --------------------------------------------------------------
UniqueFd make_eventfd();
void signal_eventfd(int event_fd);          // thread-safe: adds 1 to the counter
std::uint64_t drain_eventfd(int event_fd);  // reads and resets the counter

}  // namespace chess::daemon

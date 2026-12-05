#pragma once
// UniqueFd: owns one file descriptor and closes it exactly once (RAII).
//
// O_CLOEXEC discipline: every descriptor this daemon opens is created with
// the close-on-exec flag *atomically* (O_CLOEXEC, SOCK_CLOEXEC, EPOLL_CLOEXEC,
// SFD_CLOEXEC, ...). Setting it afterwards with fcntl() is too late in a
// threaded program: another thread may fork+exec in between, and the child
// would inherit (and keep open) our socket, pipe or book file.

#include <cerrno>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <unistd.h>

namespace chess::daemon {

class UniqueFd {
public:
    UniqueFd() = default;
    explicit UniqueFd(int fd) noexcept : fd_(fd) {}
    UniqueFd(UniqueFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if (this != &other) reset(std::exchange(other.fd_, -1));
        return *this;
    }
    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;
    ~UniqueFd() { reset(); }

    int get() const noexcept { return fd_; }
    explicit operator bool() const noexcept { return fd_ >= 0; }
    int release() noexcept { return std::exchange(fd_, -1); }
    // Never retry close() on EINTR on Linux: the descriptor is already gone.
    void reset(int fd = -1) noexcept {
        if (fd_ >= 0) ::close(fd_);
        fd_ = fd;
    }

private:
    int fd_ = -1;
};

// "what: strerror(err)"
inline std::string errno_message(std::string_view what, int err = errno) {
    return std::string(what) + ": " + std::generic_category().message(err);
}

// Throws std::system_error for errno (setup code: a daemon that cannot create
// its epoll instance has nothing sensible left to do).
[[noreturn]] inline void throw_errno(const char* what, int err = errno) {
    throw std::system_error(err, std::generic_category(), what);
}

}  // namespace chess::daemon

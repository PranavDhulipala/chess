#include "daemon/systemd.hpp"

#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace chess::daemon {

namespace {

template <typename T>
bool parse_number(std::string_view s, T& out) {
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && p == s.data() + s.size();
}

}  // namespace

std::expected<int, std::string> parse_listen_fds(const char* listen_pid, const char* listen_fds, pid_t self) {
    if (!listen_pid || !listen_fds) return 0;
    long pid = 0;
    if (!parse_number(std::string_view(listen_pid), pid)) return std::unexpected("LISTEN_PID is not a number");
    // Inherited from a parent that was socket-activated: not for us.
    if (pid != self) return 0;
    int count = 0;
    if (!parse_number(std::string_view(listen_fds), count) || count < 0) return std::unexpected("LISTEN_FDS is not a count");
    if (count > 64) return std::unexpected("LISTEN_FDS is implausibly large");
    return count;
}

std::expected<std::vector<UniqueFd>, std::string> take_listen_fds() {
    // BEGIN SOLUTION(track6): Parse LISTEN_PID/LISTEN_FDS, unset them (and LISTEN_FDNAMES), then take fds 3..3+n-1, setting FD_CLOEXEC on each.
    const auto count = parse_listen_fds(std::getenv("LISTEN_PID"), std::getenv("LISTEN_FDS"), getpid());
    // Unset first: whatever happens next, no child of ours may think they're its fds.
    unsetenv("LISTEN_PID");
    unsetenv("LISTEN_FDS");
    unsetenv("LISTEN_FDNAMES");
    if (!count) return std::unexpected(count.error());

    std::vector<UniqueFd> fds;
    for (int fd = ListenFdsStart; fd < ListenFdsStart + *count; ++fd) {
        // systemd passes them *without* close-on-exec (they had to survive its
        // exec of us). Set it now, before we start any thread or child.
        const int flags = fcntl(fd, F_GETFD);
        if (flags < 0) return std::unexpected(errno_message("passed fd " + std::to_string(fd)));
        if (fcntl(fd, F_SETFD, flags | FD_CLOEXEC) != 0) return std::unexpected(errno_message("fcntl(FD_CLOEXEC)"));
        fds.emplace_back(fd);
    }
    return fds;
    // STUB return std::unexpected("TODO(track6): take_listen_fds");
    // END SOLUTION
}

bool notify(std::string_view state) {
    // BEGIN SOLUTION(track6): Send `state` as one datagram to the AF_UNIX socket named by $NOTIFY_SOCKET ('@' means the abstract namespace).
    const char* path = std::getenv("NOTIFY_SOCKET");
    if (!path || !*path) return false;
    const std::size_t len = std::strlen(path);
    sockaddr_un addr{};
    if (len >= sizeof(addr.sun_path)) return false;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path, len);
    if (addr.sun_path[0] == '@') addr.sun_path[0] = '\0';  // abstract socket: no file, name starts with NUL
    const auto addr_len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + len);

    UniqueFd sock(socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0));
    if (!sock) return false;
    const ssize_t n = sendto(sock.get(), state.data(), state.size(), MSG_NOSIGNAL, reinterpret_cast<const sockaddr*>(&addr), addr_len);
    return n == static_cast<ssize_t>(state.size());
    // STUB (void)state;
    // STUB return false;
    // END SOLUTION
}

}  // namespace chess::daemon

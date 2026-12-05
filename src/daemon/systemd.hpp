#pragma once
// The two systemd protocols a daemon needs, written by hand (they are tiny,
// and this way the daemon has no libsystemd dependency and you see what
// sd_listen_fds() and sd_notify() really do).
//
// Socket activation: systemd creates and binds the listening socket itself
// (chess-analyzerd.socket), starts the service on the first connection, and
// passes the socket as fd 3 (SD_LISTEN_FDS_START), with
//   LISTEN_PID=<our pid>   (so a child that inherits the environment won't
//                           mistake the fds for its own)
//   LISTEN_FDS=<count>
// Benefits: the socket exists before the daemon (clients never get ECONNREFUSED
// during start or restart), and the daemon needs no permission to bind /run.
//
// Readiness: with Type=notify, systemd waits until we send "READY=1" as a
// datagram to the AF_UNIX socket in $NOTIFY_SOCKET.

#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include <sys/types.h>

#include "daemon/fd.hpp"

namespace chess::daemon {

inline constexpr int ListenFdsStart = 3;  // SD_LISTEN_FDS_START

// The pure part of sd_listen_fds(): how many fds were passed to `self`?
// 0 if the variables are absent or meant for another process; an error if
// they are malformed.
std::expected<int, std::string> parse_listen_fds(const char* listen_pid, const char* listen_fds, pid_t self);

// Takes ownership of the passed sockets (fd 3, 4, ...): marks them
// close-on-exec and unsets LISTEN_PID/LISTEN_FDS/LISTEN_FDNAMES so children
// don't see them. Empty if not socket-activated.
std::expected<std::vector<UniqueFd>, std::string> take_listen_fds();

// Sends `state` ("READY=1", "STOPPING=1", "STATUS=...", "RELOADING=1") to
// $NOTIFY_SOCKET. Returns false if not running under systemd (no variable)
// or if sending failed: callers carry on either way.
bool notify(std::string_view state);

}  // namespace chess::daemon

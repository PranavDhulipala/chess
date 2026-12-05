#pragma once
// The classic Unix process model, by hand: fork + exec, a pidfd to watch the
// child, waitid to reap it.
//
// Track 4's ChildProcess uses posix_spawn, which is what you should usually
// use. This is the long way round, to see what posix_spawn does for you:
// what may run between fork and exec (only async-signal-safe calls), how the
// parent learns that exec failed, and why the signal mask must be reset.
//
// A pidfd is a file descriptor that refers to one process. Unlike a pid it
// can't be recycled: once the process is reaped, a pid may soon name another
// process, so kill(pid) could hit a stranger; pidfd_send_signal(pidfd) can't.
// It becomes readable when the process exits, so it fits in epoll.

#include <expected>
#include <string>
#include <vector>

#include <sys/types.h>

#include "daemon/fd.hpp"

namespace chess::daemon {

struct SpawnOptions {
    std::vector<std::string> argv{};       // argv[0] is looked up in PATH if it has no '/'
    std::vector<std::string> extra_env{};  // "NAME=value", added to our environment
    std::vector<int> pass_fds{};           // become fds 3, 4, ... in the child
    bool set_listen_pid = false;           // add LISTEN_PID=<child pid> and LISTEN_FDS=<pass_fds.size()>
};

struct Child {
    pid_t pid = -1;
    UniqueFd pidfd;  // readable once the child has exited
};

// fork + exec. Fails (with exec's errno message) if the program could not be
// started: the child reports exec failure back over a close-on-exec pipe.
std::expected<Child, std::string> spawn(const SpawnOptions& options);

// Reaps the child: its exit code, or 128 + signal number if a signal killed
// it (the shell's convention). With `wait == false`, returns an error
// "running" if it hasn't exited yet.
std::expected<int, std::string> reap(const Child& child, bool wait = true);

// Sends a signal through the pidfd (never hits a recycled pid).
bool send_signal(const Child& child, int signal);

}  // namespace chess::daemon

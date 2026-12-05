#pragma once
// A tiny process supervisor (chess_analyzerd --supervise): runs the daemon as
// a child, restarts it with exponential backoff when it dies, and forwards
// SIGTERM/SIGINT/SIGHUP to it. This is what systemd's Restart=on-failure
// does for you; use it where there is no systemd (a container, a dev shell).
//
// One epoll loop waits on: the child's pidfd (it exited), a signalfd
// (we're asked to stop) and a timerfd (backoff over, start again).

#include <chrono>
#include <string>
#include <vector>

namespace chess::daemon {

struct SupervisorOptions {
    std::vector<std::string> child_argv;
    std::vector<int> listen_fds;  // passed on to every child (socket activation, by us)
    int signal_fd = -1;           // signalfd for SIGTERM/SIGINT/SIGHUP (required)
    std::chrono::milliseconds min_backoff{250};
    std::chrono::milliseconds max_backoff{30'000};
    std::chrono::milliseconds stable_after{10'000};  // a child that ran this long resets the backoff
};

// Returns the exit code for the supervisor: the child's, after a requested stop.
int run_supervisor(const SupervisorOptions& options);

}  // namespace chess::daemon

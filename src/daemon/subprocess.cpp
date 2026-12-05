#include "daemon/subprocess.hpp"

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

#ifndef P_PIDFD
#define P_PIDFD 3  // older headers
#endif

namespace chess::daemon {

namespace {

// glibc 2.36+ has wrappers in <sys/pidfd.h>, but glibc 2.39's header lacks
// extern "C" (a C++ link error). The raw system calls are just as simple.
int pidfd_open(pid_t pid, unsigned flags) { return static_cast<int>(syscall(SYS_pidfd_open, pid, flags)); }
int pidfd_send_signal(int pidfd, int sig) { return static_cast<int>(syscall(SYS_pidfd_send_signal, pidfd, sig, nullptr, 0)); }

constexpr int FirstPassedFd = 3;  // SD_LISTEN_FDS_START
constexpr int MaxPassedFds = 64;

// Finds `name` in $PATH, like the shell. Done in the parent: after fork() in a
// threaded program we may not allocate (another thread may have held the
// malloc lock at the moment of fork, and that lock is copied locked).
std::string resolve_program(const std::string& name) {
    if (name.find('/') != std::string::npos) return name;
    const char* path = std::getenv("PATH");
    std::string_view dirs = path ? path : "/usr/local/bin:/usr/bin:/bin";
    while (!dirs.empty()) {
        const auto colon = dirs.find(':');
        const auto dir = dirs.substr(0, colon);
        std::string candidate = std::string(dir.empty() ? "." : dir) + "/" + name;
        if (access(candidate.c_str(), X_OK) == 0) return candidate;
        if (colon == std::string_view::npos) break;
        dirs.remove_prefix(colon + 1);
    }
    return {};
}

// Async-signal-safe integer formatting (no snprintf after fork).
void format_pid(char* out, pid_t pid) {
    char digits[16];
    int n = 0;
    auto v = static_cast<unsigned long>(pid);
    do {
        digits[n++] = static_cast<char>('0' + v % 10);
        v /= 10;
    } while (v != 0);
    while (n > 0) *out++ = digits[--n];
    *out = '\0';
}

}  // namespace

std::expected<Child, std::string> spawn(const SpawnOptions& options) {
    if (options.argv.empty()) return std::unexpected("spawn: empty argv");

    // Everything the child needs is prepared *before* fork.
    const std::string program = resolve_program(options.argv[0]);
    if (program.empty()) return std::unexpected(options.argv[0] + ": not found in PATH");
    std::vector<char*> argv;
    for (const auto& a : options.argv) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    std::vector<std::string> env_storage = options.extra_env;
    std::string listen_pid = "LISTEN_PID=" + std::string(24, '\0');  // digits are filled in by the child
    if (options.set_listen_pid) env_storage.push_back("LISTEN_FDS=" + std::to_string(options.pass_fds.size()));
    std::vector<char*> envp;
    for (char** e = environ; *e; ++e) {
        const std::string_view var(*e);
        if (options.set_listen_pid && (var.starts_with("LISTEN_PID=") || var.starts_with("LISTEN_FDS=") || var.starts_with("LISTEN_FDNAMES="))) continue;
        envp.push_back(*e);
    }
    for (auto& e : env_storage) envp.push_back(e.data());
    if (options.set_listen_pid) envp.push_back(listen_pid.data());
    envp.push_back(nullptr);
    if (options.pass_fds.size() > MaxPassedFds) return std::unexpected("spawn: too many fds to pass");
    const int nfds = static_cast<int>(options.pass_fds.size());
    const int* pass = options.pass_fds.data();
    const bool set_pid = options.set_listen_pid;

    // BEGIN SOLUTION(track6): Make a close-on-exec "exec failed" pipe, fork; in the child use only async-signal-safe calls (move fds into place, reset the signal mask and SIGPIPE, fill in LISTEN_PID, execve, report errno); in the parent read the pipe, then open a pidfd.
    int err_pipe[2];
    if (pipe2(err_pipe, O_CLOEXEC) != 0) return std::unexpected(errno_message("pipe2"));

    const pid_t pid = fork();
    if (pid < 0) {
        const int e = errno;
        close(err_pipe[0]);
        close(err_pipe[1]);
        return std::unexpected(errno_message("fork", e));
    }
    if (pid == 0) {
        // ---- child: async-signal-safe functions only, then execve or _exit ----
        close(err_pipe[0]);
        // Move the error pipe and the fds to pass above the target range, so
        // placing fd i at 3+i can't overwrite one we still need.
        int err_fd = fcntl(err_pipe[1], F_DUPFD_CLOEXEC, FirstPassedFd + nfds);
        int moved[MaxPassedFds];
        for (int i = 0; i < nfds; ++i) moved[i] = fcntl(pass[i], F_DUPFD_CLOEXEC, FirstPassedFd + nfds);
        for (int i = 0; i < nfds; ++i) dup2(moved[i], FirstPassedFd + i);  // dup2 clears FD_CLOEXEC on the copy
        // Whatever else is open without O_CLOEXEC (leaked into *us* by our
        // parent or a careless library) must not reach the child: mark every
        // fd above the passed ones close-on-exec. (systemd does the same.)
        close_range(static_cast<unsigned>(FirstPassedFd + nfds), ~0u, CLOSE_RANGE_CLOEXEC);

        // The parent may have signals blocked (a daemon blocks SIGTERM for its
        // signalfd), and the mask survives exec: unblock everything, or the
        // child could never be stopped with SIGTERM.
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        // An ignored signal stays ignored across exec, too (track 4 ignores SIGPIPE).
        signal(SIGPIPE, SIG_DFL);

        if (set_pid) format_pid(listen_pid.data() + 11, getpid());
        execve(program.c_str(), argv.data(), envp.data());
        const int e = errno;
        const ssize_t w = write(err_fd, &e, sizeof(e));
        (void)w;
        _exit(127);
    }

    // ---- parent ----
    close(err_pipe[1]);
    int child_errno = 0;
    ssize_t n;
    do {
        n = read(err_pipe[0], &child_errno, sizeof(child_errno));
    } while (n < 0 && errno == EINTR);
    close(err_pipe[0]);
    if (n == static_cast<ssize_t>(sizeof(child_errno))) {
        // exec failed: the child has exited with 127; reap it so no zombie stays.
        int status = 0;
        waitpid(pid, &status, 0);
        return std::unexpected(errno_message("exec " + program, child_errno));
    }
    // n == 0: the pipe was closed by a successful exec (that's what O_CLOEXEC is for here).

    // No race: the child can't be reaped (so its pid can't be reused) until we
    // wait for it, so pidfd_open(pid) is sure to name *our* child.
    Child child;
    child.pid = pid;
    child.pidfd.reset(pidfd_open(pid, 0));  // pidfds are always close-on-exec
    if (!child.pidfd) {
        const int e = errno;
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        return std::unexpected(errno_message("pidfd_open", e));
    }
    return child;
    // STUB (void)format_pid; (void)pidfd_open; (void)nfds; (void)pass; (void)set_pid;
    // STUB return std::unexpected("TODO(track6): spawn");
    // END SOLUTION
}

std::expected<int, std::string> reap(const Child& child, bool wait) {
    // BEGIN SOLUTION(track6): waitid(P_PIDFD, ...) with WEXITED (and WNOHANG unless waiting); exit code, or 128 + signal if killed.
    siginfo_t info{};
    int rc;
    do {
        rc = waitid(static_cast<idtype_t>(P_PIDFD), static_cast<id_t>(child.pidfd.get()), &info, WEXITED | (wait ? 0 : WNOHANG));
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) return std::unexpected(errno_message("waitid"));
    if (info.si_pid == 0) return std::unexpected("running");  // WNOHANG and not exited yet
    if (info.si_code == CLD_EXITED) return info.si_status;
    return 128 + info.si_status;  // CLD_KILLED or CLD_DUMPED: si_status is the signal
    // STUB (void)child; (void)wait;
    // STUB return std::unexpected("TODO(track6): reap");
    // END SOLUTION
}

bool send_signal(const Child& child, int signal) {
    return pidfd_send_signal(child.pidfd.get(), signal) == 0;
}

}  // namespace chess::daemon

#include "daemon/supervisor.hpp"

#include <algorithm>
#include <csignal>
#include <cstring>
#include <optional>

#include "daemon/event_loop.hpp"
#include "daemon/log.hpp"
#include "daemon/subprocess.hpp"
#include "daemon/systemd.hpp"

namespace chess::daemon {

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

class Supervisor {
public:
    explicit Supervisor(const SupervisorOptions& o) : options_(o), backoff_(o.min_backoff) {
        loop_.add(options_.signal_fd, EPOLLIN, [this](std::uint32_t) { on_signal(); });
        loop_.add(timer_.get(), EPOLLIN, [this](std::uint32_t) {
            read_timer(timer_.get());
            if (!stopping_) start_child();
        });
    }

    int run() {
        start_child();
        notify("READY=1");
        loop_.run();
        return exit_code_;
    }

private:
    void start_child() {
        auto child = spawn({.argv = options_.child_argv,
                            .extra_env = {},
                            .pass_fds = options_.listen_fds,
                            .set_listen_pid = !options_.listen_fds.empty()});
        if (!child) {
            log_error("cannot start the worker: {}", child.error());
            schedule_restart();
            return;
        }
        child_ = std::move(*child);
        started_ = Clock::now();
        loop_.add(child_->pidfd.get(), EPOLLIN, [this](std::uint32_t) { on_child_exit(); });
        log_info("worker started, pid {}", child_->pid);
    }

    void on_child_exit() {
        const auto code = reap(*child_);
        loop_.remove(child_->pidfd.get());
        const pid_t pid = child_->pid;
        child_.reset();
        const int status = code.value_or(1);
        if (stopping_) {
            log_info("worker {} exited with {}; supervisor done", pid, status);
            exit_code_ = status;
            loop_.stop();
            return;
        }
        log_warning("worker {} {} {}; restarting in {} ms", pid, status > 128 ? "killed by signal" : "exited with",
                    status > 128 ? status - 128 : status, backoff_.count());
        if (Clock::now() - started_ >= options_.stable_after) backoff_ = options_.min_backoff;
        schedule_restart();
    }

    void schedule_restart() {
        // Exponential backoff: a worker that crashes at once must not turn
        // the supervisor into a fork bomb.
        arm_timer(timer_.get(), backoff_);
        backoff_ = std::min(backoff_ * 2, options_.max_backoff);
    }

    void on_signal() {
        while (const auto sig = read_signal(options_.signal_fd)) {
            if (*sig == SIGHUP) {
                if (child_) send_signal(*child_, SIGHUP);
                continue;
            }
            // SIGTERM / SIGINT: stop the worker, then ourselves.
            log_info("SIG{}: stopping the worker", sigabbrev_np(*sig));
            stopping_ = true;
            notify("STOPPING=1");
            arm_timer(timer_.get(), milliseconds(0));  // cancel a pending restart
            if (child_) send_signal(*child_, SIGTERM);
            else loop_.stop();
        }
    }

    SupervisorOptions options_;
    EventLoop loop_;
    UniqueFd timer_ = make_timerfd();
    std::optional<Child> child_;
    Clock::time_point started_;
    milliseconds backoff_;
    bool stopping_ = false;
    int exit_code_ = 0;
};

}  // namespace

int run_supervisor(const SupervisorOptions& options) {
    return Supervisor(options).run();
}

}  // namespace chess::daemon

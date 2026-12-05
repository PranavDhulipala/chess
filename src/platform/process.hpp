#pragma once
// A child process connected to us by pipes: we write lines to its stdin and
// read lines from its stdout. Used to run a UCI engine such as Stockfish.
//
// The operating-system details (CreateProcess on Windows, posix_spawn on
// Linux) are hidden behind a pointer to an implementation ("pimpl"), so this
// header includes no <windows.h> and no <unistd.h>.
//
// Threading: one thread may write while another reads (they use different
// pipes). kill() may be called from any thread; it makes a blocked
// read_line() return std::nullopt. Everything else is single-threaded.

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chess {

// Extra control over how the child starts (track 11: sandboxing).
struct SpawnOptions {
    // POSIX only. Runs in the child after fork() and before exec(), e.g. to
    // drop privileges and install a seccomp filter (security::Sandbox). It
    // must be async-signal-safe: system calls only, no malloc, no locks.
    // Return 0 to go on, or an errno value to abort: spawn() then fails.
    int (*before_exec)(const void* context) = nullptr;
    const void* context = nullptr;
};

class ChildProcess {
public:
    // Starts `exe` with `args`. stderr is merged into stdout.
    static std::expected<ChildProcess, std::string> spawn(const std::filesystem::path& exe,
                                                          const std::vector<std::string>& args = {},
                                                          const SpawnOptions& options = {});

    // The longest line read_line() returns; longer lines are cut here (the
    // rest of the line is dropped). A child that never sends '\n' cannot
    // make us buffer without limit.
    static constexpr std::size_t MaxLineLength = 64 * 1024;

    ChildProcess(ChildProcess&&) noexcept;
    ChildProcess& operator=(ChildProcess&&) noexcept;
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    ~ChildProcess();  // kills the process if it is still running, then reaps it

    // Writes `line` plus '\n'. Returns false if the pipe is broken (process gone).
    bool write_line(std::string_view line);

    // Blocks until a whole line arrives ('\n' and any '\r' removed).
    // Returns std::nullopt at end of file: the process exited or was killed.
    std::optional<std::string> read_line();

    // Waits up to `timeout` for the process to exit; returns its exit code.
    std::optional<int> wait_for(std::chrono::milliseconds timeout);

    // Forcibly ends the process (TerminateProcess / SIGKILL). Safe to call twice.
    void kill();

private:
    struct Impl;
    explicit ChildProcess(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess

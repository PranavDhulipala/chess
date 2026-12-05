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
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chess {

class ChildProcess {
public:
    // Starts `exe` with `args`. stderr is merged into stdout.
    static std::expected<ChildProcess, std::string> spawn(const std::filesystem::path& exe,
                                                          const std::vector<std::string>& args = {});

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

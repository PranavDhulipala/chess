/**
 * @file process.hpp
 * @brief ChildProcess, a child process we talk to by lines over pipes (used to
 *        run a UCI engine such as Stockfish).
 *
 * The operating-system details (CreateProcess on Windows, posix_spawnp on
 * Linux) are hidden behind a pointer to an implementation ("pimpl"), so this
 * header includes no <windows.h> and no <unistd.h>.
 */
#pragma once

#include <chrono>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chess {

/**
 * @brief A running child process: we write lines to its stdin and read lines
 *        from its stdout (stderr is merged into stdout).
 *
 * Threading: one thread may write while another reads (they use different
 * pipes). kill() may be called from any thread; it makes a blocked
 * read_line() return std::nullopt. Everything else is single-threaded.
 * A moved-from ChildProcess may only be destroyed or assigned to.
 */
class ChildProcess {
public:
    /**
     * @brief Starts a program.
     * @param exe The program; on Linux a bare name is looked up on PATH.
     * @param args The arguments, not including the program name.
     * @return The running process, or a message saying why it could not start.
     */
    static std::expected<ChildProcess, std::string> spawn(const std::filesystem::path& exe,
                                                          const std::vector<std::string>& args = {});

    /** @brief Takes over another process handle. */
    ChildProcess(ChildProcess&&) noexcept;
    /** @brief Ends the process held here (as the destructor does), then takes over another. */
    ChildProcess& operator=(ChildProcess&&) noexcept;
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    /** @brief Closes stdin, kills the process if it is still running, and reaps it. */
    ~ChildProcess();

    /**
     * @brief Writes a line to the process's stdin.
     * @param line The text, without the newline; '\n' is appended.
     * @return False if the pipe is broken (the process is gone).
     */
    bool write_line(std::string_view line);

    /**
     * @brief Reads one line from the process's stdout, blocking until it arrives.
     * @return The line without its '\n' (and any '\r'), or std::nullopt at end
     *         of file: the process exited or was killed. A final line without a
     *         '\n' is returned as is.
     */
    std::optional<std::string> read_line();

    /**
     * @brief Waits for the process to exit.
     * @param timeout The longest time to wait.
     * @return The exit code (on Linux, 128 + signal number if a signal ended
     *         it), or std::nullopt if it is still running.
     */
    std::optional<int> wait_for(std::chrono::milliseconds timeout);

    /** @brief Forcibly ends the process (TerminateProcess / SIGKILL); safe to call twice. */
    void kill();

private:
    struct Impl;
    explicit ChildProcess(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess

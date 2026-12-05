#pragma once
// AsyncChildProcess: a child process whose stdin/stdout are Asio streams, so
// we can co_await reads and writes (with timeouts and cancellation) instead of
// dedicating a blocked thread to each pipe as track 4 does.
//
// - Windows: anonymous pipes (CreatePipe) cannot do overlapped I/O, so Asio
//   cannot wait on them. We create *named* pipes whose server ends (ours) are
//   opened with FILE_FLAG_OVERLAPPED, wrap them in asio::windows::stream_handle,
//   and hand ordinary synchronous client ends to the child.
// - POSIX: ordinary pipes; Asio's reactor (epoll) waits on the file
//   descriptors through asio::posix::stream_descriptor.
//
// All member functions must be called on the executor the streams belong to.

#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <asio/any_io_executor.hpp>
#ifdef _WIN32
#include <asio/windows/stream_handle.hpp>
#else
#include <asio/posix/stream_descriptor.hpp>
#endif

namespace chess::async {

class AsyncChildProcess {
public:
#ifdef _WIN32
    using Stream = asio::windows::stream_handle;
#else
    using Stream = asio::posix::stream_descriptor;
#endif

    // Starts `exe`; its stdout and stderr both go to out().
    static std::expected<std::unique_ptr<AsyncChildProcess>, std::string> spawn(
        const asio::any_io_executor& executor, const std::filesystem::path& exe,
        const std::vector<std::string>& args = {});

    ~AsyncChildProcess();  // closes the pipes, kills the process if still running, reaps it
    AsyncChildProcess(const AsyncChildProcess&) = delete;
    AsyncChildProcess& operator=(const AsyncChildProcess&) = delete;

    Stream& in() { return in_; }    // write: the child's stdin
    Stream& out() { return out_; }  // read: the child's stdout

    // Closes both pipes (pending operations complete with operation_aborted)
    // and forcibly ends the process. Safe to call twice.
    void kill();

private:
#ifdef _WIN32
    using Native = void*;  // HANDLE
#else
    using Native = int;  // pid_t
#endif
    AsyncChildProcess(const asio::any_io_executor& executor, Native process);

    Native process_;
    Stream in_;
    Stream out_;
};

}  // namespace chess::async

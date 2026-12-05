#include "platform/process.hpp"

#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <mutex>
#include <thread>

extern char** environ;
#endif

namespace chess {

namespace {

// Splits one line off the front of `buffer`, if it holds a whole line.
// `discarding` is true while we skip the rest of a line that was too long.
std::optional<std::string> take_line(std::string& buffer, bool& discarding) {
    constexpr std::size_t max = ChildProcess::MaxLineLength;
    // BEGIN SOLUTION(track11): Never hold more than MaxLineLength of one line: cut an over-long line there and drop the rest of it, up to and including its '\n' (so its tail can't pose as a new line).
    for (;;) {
        const auto nl = buffer.find('\n');
        if (nl == std::string::npos) {
            if (discarding) {
                buffer.clear();  // still inside the over-long line
            } else if (buffer.size() > max) {
                discarding = true;
                std::string line = buffer.substr(0, max);
                buffer.clear();
                return line;
            }
            return std::nullopt;
        }
        std::string line = buffer.substr(0, nl);
        buffer.erase(0, nl + 1);
        if (std::exchange(discarding, false)) continue;  // that was the tail of a cut line
        if (line.size() > max) line.resize(max);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return line;
    }
    // STUB (void)max; (void)discarding;
    // STUB const auto nl = buffer.find('\n');
    // STUB if (nl == std::string::npos) return std::nullopt;
    // STUB std::string line = buffer.substr(0, nl);
    // STUB buffer.erase(0, nl + 1);
    // STUB if (!line.empty() && line.back() == '\r') line.pop_back();
    // STUB return line;
    // END SOLUTION
}

}  // namespace

#ifdef _WIN32
// ============================================================================
// Windows: CreateProcessW with anonymous pipes.
// ============================================================================

namespace {

std::string last_error_message() {
    const DWORD code = GetLastError();
    char* text = nullptr;
    FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   code, 0, reinterpret_cast<char*>(&text), 0, nullptr);
    std::string msg = text ? text : "unknown error";
    LocalFree(text);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == '.')) msg.pop_back();
    return msg + " (error " + std::to_string(code) + ")";
}

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// Quotes one argument the way the Microsoft C runtime parses command lines:
// backslashes are literal, except right before a quote.
std::wstring quote_argument(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (std::size_t i = 0;; ++i) {
        std::size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++i;
            ++backslashes;
        }
        if (i == arg.size()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
        } else {
            out.append(backslashes, L'\\');
        }
        out.push_back(arg[i]);
    }
    out.push_back(L'"');
    return out;
}

void close_handle(HANDLE& h) {
    if (h) CloseHandle(h);
    h = nullptr;
}

}  // namespace

struct ChildProcess::Impl {
    HANDLE process = nullptr;
    HANDLE stdin_write = nullptr;
    HANDLE stdout_read = nullptr;
    std::string buffer;
    bool discarding = false;  // skipping the rest of an over-long line

    ~Impl() {
        close_handle(stdin_write);  // many programs exit on their own when stdin closes
        if (process) {
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) TerminateProcess(process, 1);
            WaitForSingleObject(process, 5000);
        }
        close_handle(process);
        close_handle(stdout_read);
    }
};

std::expected<ChildProcess, std::string> ChildProcess::spawn(const std::filesystem::path& exe,
                                                             const std::vector<std::string>& args,
                                                             const SpawnOptions& options) {
    if (options.before_exec) return std::unexpected("cannot start " + exe.string() + ": before_exec hooks are POSIX only");
    // BEGIN SOLUTION(track4): Create two pipes, start the child with them as its stdin/stdout, and keep only our ends.
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};  // TRUE: handles may be inherited
    HANDLE out_read = nullptr, out_write = nullptr, in_read = nullptr, in_write = nullptr;
    if (!CreatePipe(&out_read, &out_write, &sa, 0)) return std::unexpected("CreatePipe: " + last_error_message());
    if (!CreatePipe(&in_read, &in_write, &sa, 0)) {
        const auto err = last_error_message();
        close_handle(out_read);
        close_handle(out_write);
        return std::unexpected("CreatePipe: " + err);
    }
    // Our ends must not be inherited, or the child would hold its own pipe open
    // and we would never see end-of-file when it exits.
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);

    // Let the child inherit *only* its two pipe ends. Without this list it
    // would inherit every inheritable handle in our process, including pipes
    // another thread is creating for another engine at the same moment.
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<std::byte> attr_buffer(attr_size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buffer.data());
    InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size);
    HANDLE inherit[2] = {in_read, out_write};
    UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr);

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in_read;
    si.StartupInfo.hStdOutput = out_write;
    si.StartupInfo.hStdError = out_write;

    std::wstring cmd = quote_argument(exe.wstring());
    for (const auto& a : args) cmd += L" " + quote_argument(widen(a));

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                   &si.StartupInfo, &pi);
    const auto err = ok ? std::string{} : last_error_message();
    DeleteProcThreadAttributeList(attrs);
    close_handle(in_read);  // the child has its own copies now
    close_handle(out_write);
    if (!ok) {
        close_handle(out_read);
        close_handle(in_write);
        return std::unexpected("cannot start " + exe.string() + ": " + err);
    }
    CloseHandle(pi.hThread);

    auto impl = std::make_unique<Impl>();
    impl->process = pi.hProcess;
    impl->stdin_write = in_write;
    impl->stdout_read = out_read;
    return ChildProcess(std::move(impl));
    // STUB (void)exe; (void)args;
    // STUB return std::unexpected("ChildProcess::spawn is not implemented yet");
    // END SOLUTION
}

bool ChildProcess::write_line(std::string_view line) {
    std::string data(line);
    data.push_back('\n');
    const char* p = data.data();
    std::size_t left = data.size();
    while (left > 0) {
        DWORD written = 0;
        if (!WriteFile(impl_->stdin_write, p, static_cast<DWORD>(left), &written, nullptr)) return false;
        p += written;
        left -= written;
    }
    return true;
}

std::optional<std::string> ChildProcess::read_line() {
    for (;;) {
        if (auto line = take_line(impl_->buffer, impl_->discarding)) return line;
        char chunk[4096];
        DWORD n = 0;
        if (!ReadFile(impl_->stdout_read, chunk, sizeof(chunk), &n, nullptr) || n == 0) {
            if (impl_->buffer.empty() || impl_->discarding) return std::nullopt;  // end of file
            return std::exchange(impl_->buffer, std::string{});  // last line had no '\n'
        }
        impl_->buffer.append(chunk, n);
    }
}

std::optional<int> ChildProcess::wait_for(std::chrono::milliseconds timeout) {
    if (WaitForSingleObject(impl_->process, static_cast<DWORD>(timeout.count())) != WAIT_OBJECT_0) return std::nullopt;
    DWORD code = 0;
    GetExitCodeProcess(impl_->process, &code);
    return static_cast<int>(code);
}

void ChildProcess::kill() {
    if (impl_ && impl_->process) TerminateProcess(impl_->process, 1);  // fails harmlessly if already gone
}

#else
// ============================================================================
// POSIX (Linux): posix_spawnp with pipes.
// ============================================================================

struct ChildProcess::Impl {
    pid_t pid = -1;
    int stdin_fd = -1;
    int stdout_fd = -1;
    std::string buffer;
    bool discarding = false;  // skipping the rest of an over-long line

    // kill() can race with wait_for(): once a child is reaped its pid may be
    // reused by an unrelated process, so never signal a reaped pid.
    std::mutex reap_mutex;
    bool reaped = false;
    int exit_code = -1;

    bool try_reap(int flags) {  // call with reap_mutex held
        if (reaped) return true;
        int status = 0;
        const pid_t r = waitpid(pid, &status, flags);
        if (r != pid) return false;
        reaped = true;
        exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        return true;
    }

    ~Impl() {
        if (stdin_fd >= 0) close(stdin_fd);
        if (pid > 0) {
            std::lock_guard lock(reap_mutex);
            if (!try_reap(WNOHANG)) {
                ::kill(pid, SIGKILL);
                try_reap(0);
            }
        }
        if (stdout_fd >= 0) close(stdout_fd);
    }
};

namespace {

// PATH lookup, done in the parent: execvp in the child may allocate.
std::string resolve_executable(const std::filesystem::path& exe) {
    const std::string s = exe.string();
    if (s.find('/') != std::string::npos) return s;
    const char* path = std::getenv("PATH");
    std::string_view dirs = path ? path : "/usr/local/bin:/usr/bin:/bin";
    while (!dirs.empty()) {
        const auto colon = dirs.find(':');
        const std::string dir(dirs.substr(0, colon));
        dirs = colon == std::string_view::npos ? std::string_view{} : dirs.substr(colon + 1);
        const std::string candidate = (dir.empty() ? std::string(".") : dir) + "/" + s;
        if (::access(candidate.c_str(), X_OK) == 0) return candidate;
    }
    return s;
}

// fork + exec, with a hook in between (posix_spawn has no place for one).
std::expected<std::pair<pid_t, std::pair<int, int>>, std::string> fork_exec(const std::filesystem::path& exe,
                                                                            const std::vector<std::string>& args,
                                                                            const SpawnOptions& options) {
    // Everything that allocates happens here, before fork().
    const std::string path = resolve_executable(exe);
    std::vector<std::string> storage{exe.string()};
    storage.insert(storage.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& s : storage) argv.push_back(s.data());
    argv.push_back(nullptr);

    // BEGIN SOLUTION(track11): Pipes for stdin/stdout plus a close-on-exec "status" pipe; fork; in the child: dup2 the pipes, reset the signal mask and SIGPIPE, run before_exec, execve, and on any failure write errno to the status pipe and _exit. In the parent: read the status pipe (EOF = exec succeeded).
    int in[2] = {-1, -1}, out[2] = {-1, -1}, status[2] = {-1, -1};
    if (pipe2(in, O_CLOEXEC) != 0 || pipe2(out, O_CLOEXEC) != 0 || pipe2(status, O_CLOEXEC) != 0) {
        const int e = errno;
        for (int fd : {in[0], in[1], out[0], out[1], status[0], status[1]}) {
            if (fd >= 0) close(fd);
        }
        return std::unexpected(std::string("pipe: ") + std::strerror(e));
    }

    const pid_t pid = fork();
    if (pid < 0) {
        const int e = errno;
        for (int fd : {in[0], in[1], out[0], out[1], status[0], status[1]}) close(fd);
        return std::unexpected(std::string("fork: ") + std::strerror(e));
    }
    if (pid == 0) {
        // The child of a multi-threaded parent: async-signal-safe calls only.
        auto fail = [&](int e) {
            [[maybe_unused]] const auto ignored = ::write(status[1], &e, sizeof(e));
            _exit(127);
        };
        if (dup2(in[0], STDIN_FILENO) < 0 || dup2(out[1], STDOUT_FILENO) < 0 || dup2(out[1], STDERR_FILENO) < 0) fail(errno);
        // Signal masks and ignored signals survive exec: undo what the parent
        // set up for itself (the daemon blocks SIGTERM for its signalfd; we
        // ignore SIGPIPE).
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        struct sigaction dfl{};
        dfl.sa_handler = SIG_DFL;
        sigaction(SIGPIPE, &dfl, nullptr);
        if (const int e = options.before_exec(options.context); e != 0) fail(e);
        execve(path.c_str(), argv.data(), environ);
        fail(errno);
    }
    close(in[0]);
    close(out[1]);
    close(status[1]);
    int child_errno = 0;
    ssize_t n;
    do {
        n = ::read(status[0], &child_errno, sizeof(child_errno));
    } while (n < 0 && errno == EINTR);
    close(status[0]);
    if (n == static_cast<ssize_t>(sizeof(child_errno))) {  // the exec never happened
        close(in[1]);
        close(out[0]);
        waitpid(pid, nullptr, 0);
        return std::unexpected(std::strerror(child_errno));
    }
    return std::pair{pid, std::pair{in[1], out[0]}};
    // STUB (void)options; (void)path;
    // STUB return std::unexpected("fork_exec is not implemented yet");
    // END SOLUTION
}

}  // namespace

std::expected<ChildProcess, std::string> ChildProcess::spawn(const std::filesystem::path& exe,
                                                             const std::vector<std::string>& args,
                                                             const SpawnOptions& options) {
    if (options.before_exec) {
        static std::once_flag sigpipe_once;
        std::call_once(sigpipe_once, [] { std::signal(SIGPIPE, SIG_IGN); });
        auto started = fork_exec(exe, args, options);
        if (!started) return std::unexpected("cannot start " + exe.string() + ": " + started.error());
        auto impl = std::make_unique<Impl>();
        impl->pid = started->first;
        impl->stdin_fd = started->second.first;
        impl->stdout_fd = started->second.second;
        return ChildProcess(std::move(impl));
    }
    // BEGIN SOLUTION(track4): Create two pipes, posix_spawnp the child with them as its stdin/stdout, and keep only our ends.
    // Writing to a pipe whose reader died raises SIGPIPE, which kills us by
    // default. Ignore it once, process-wide; write() then fails with EPIPE.
    static std::once_flag sigpipe_once;
    std::call_once(sigpipe_once, [] { std::signal(SIGPIPE, SIG_IGN); });

    int in[2], out[2];
    // O_CLOEXEC: our ends close automatically in any child we (or another thread) start.
    if (pipe2(in, O_CLOEXEC) != 0) return std::unexpected(std::string("pipe: ") + std::strerror(errno));
    if (pipe2(out, O_CLOEXEC) != 0) {
        const int e = errno;
        close(in[0]);
        close(in[1]);
        return std::unexpected(std::string("pipe: ") + std::strerror(e));
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in[0], STDIN_FILENO);  // dup2 clears O_CLOEXEC on the copy
    posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, out[1], STDERR_FILENO);

    std::vector<std::string> storage{exe.string()};
    storage.insert(storage.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& s : storage) argv.push_back(s.data());
    argv.push_back(nullptr);

    pid_t pid = -1;
    const int rc = posix_spawnp(&pid, storage[0].c_str(), &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(in[0]);
    close(out[1]);
    if (rc != 0) {
        close(in[1]);
        close(out[0]);
        return std::unexpected("cannot start " + exe.string() + ": " + std::strerror(rc));
    }

    auto impl = std::make_unique<Impl>();
    impl->pid = pid;
    impl->stdin_fd = in[1];
    impl->stdout_fd = out[0];
    return ChildProcess(std::move(impl));
    // STUB (void)exe; (void)args;
    // STUB return std::unexpected("ChildProcess::spawn is not implemented yet");
    // END SOLUTION
}

bool ChildProcess::write_line(std::string_view line) {
    std::string data(line);
    data.push_back('\n');
    const char* p = data.data();
    std::size_t left = data.size();
    while (left > 0) {
        const ssize_t n = ::write(impl_->stdin_fd, p, left);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;  // EPIPE: the process is gone
        }
        p += n;
        left -= static_cast<std::size_t>(n);
    }
    return true;
}

std::optional<std::string> ChildProcess::read_line() {
    for (;;) {
        if (auto line = take_line(impl_->buffer, impl_->discarding)) return line;
        char chunk[4096];
        const ssize_t n = ::read(impl_->stdout_fd, chunk, sizeof(chunk));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            if (impl_->buffer.empty() || impl_->discarding) return std::nullopt;
            return std::exchange(impl_->buffer, std::string{});
        }
        impl_->buffer.append(chunk, static_cast<std::size_t>(n));
    }
}

std::optional<int> ChildProcess::wait_for(std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        {
            std::lock_guard lock(impl_->reap_mutex);
            if (impl_->try_reap(WNOHANG)) return impl_->exit_code;
        }
        if (std::chrono::steady_clock::now() >= deadline) return std::nullopt;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void ChildProcess::kill() {
    if (!impl_) return;
    std::lock_guard lock(impl_->reap_mutex);
    if (!impl_->reaped) ::kill(impl_->pid, SIGKILL);
}

#endif

ChildProcess::ChildProcess(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
ChildProcess::ChildProcess(ChildProcess&&) noexcept = default;
ChildProcess& ChildProcess::operator=(ChildProcess&&) noexcept = default;
ChildProcess::~ChildProcess() = default;

}  // namespace chess

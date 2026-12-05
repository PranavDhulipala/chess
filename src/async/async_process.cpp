#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include "async/async_process.hpp"  // Asio first: it includes <winsock2.h> before <windows.h>

#include <atomic>
#include <cstring>
#include <utility>

#ifdef _WIN32
#include <windows.h>

#include <cstddef>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <mutex>

extern char** environ;
#endif

namespace chess::async {

AsyncChildProcess::AsyncChildProcess(const asio::any_io_executor& executor, Native process)
    : process_(process), in_(executor), out_(executor) {}

#ifdef _WIN32
// ============================================================================
// Windows: overlapped named pipes + CreateProcessW.
// ============================================================================

namespace {

std::string last_error_message(const char* what) {
    const DWORD code = GetLastError();
    char* text = nullptr;
    FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   code, 0, reinterpret_cast<char*>(&text), 0, nullptr);
    std::string msg = text ? text : "unknown error";
    LocalFree(text);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == '.')) msg.pop_back();
    return std::string(what) + ": " + msg + " (error " + std::to_string(code) + ")";
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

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
        out.append(arg[i] == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        out.push_back(arg[i]);
    }
    out.push_back(L'"');
    return out;
}

// Owns a HANDLE until released: keeps the error paths leak-free.
struct UniqueHandle {
    HANDLE h = nullptr;
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE handle) : h(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
    UniqueHandle(UniqueHandle&& o) noexcept : h(std::exchange(o.h, nullptr)) {}
    UniqueHandle& operator=(UniqueHandle&& o) noexcept {
        if (this != &o) {
            if (h) CloseHandle(h);
            h = std::exchange(o.h, nullptr);
        }
        return *this;
    }
    ~UniqueHandle() {
        if (h) CloseHandle(h);
    }
    HANDLE release() { return std::exchange(h, nullptr); }
    explicit operator bool() const { return h != nullptr; }
};

// One pipe: our end is the overlapped server end, the child's end is a
// normal (synchronous, inheritable) client end.
struct PipePair {
    UniqueHandle ours;
    UniqueHandle theirs;
};

std::expected<PipePair, std::string> make_pipe(bool child_writes) {
    // BEGIN SOLUTION(track5): Create a uniquely named overlapped pipe for us (not inheritable) and open its inheritable, synchronous client end for the child.
    static std::atomic<unsigned> counter{0};
    const std::wstring name = L"\\\\.\\pipe\\chesscpp-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                              std::to_wstring(counter.fetch_add(1));
    const DWORD direction = child_writes ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND;
    PipePair p;
    // FILE_FLAG_FIRST_PIPE_INSTANCE: fail rather than join somebody else's pipe of that name.
    p.ours = UniqueHandle(CreateNamedPipeW(name.c_str(), direction | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                           PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                           1, 4096, 4096, 0, nullptr));  // nullptr: not inheritable
    if (!p.ours) return std::unexpected(last_error_message("CreateNamedPipeW"));

    SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
    // The child's end is synchronous (no FILE_FLAG_OVERLAPPED): programs expect
    // ordinary blocking stdin/stdout. Opening it connects the pipe.
    const DWORD access = child_writes ? (GENERIC_WRITE | FILE_READ_ATTRIBUTES) : (GENERIC_READ | FILE_WRITE_ATTRIBUTES);
    p.theirs = UniqueHandle(CreateFileW(name.c_str(), access, 0, &inheritable, OPEN_EXISTING, 0, nullptr));
    if (!p.theirs) return std::unexpected(last_error_message("CreateFileW (pipe client)"));
    return p;
    // STUB (void)child_writes;
    // STUB return std::unexpected("make_pipe is not implemented yet");
    // END SOLUTION
}

}  // namespace

std::expected<std::unique_ptr<AsyncChildProcess>, std::string> AsyncChildProcess::spawn(
    const asio::any_io_executor& executor, const std::filesystem::path& exe, const std::vector<std::string>& args) {
    auto stdout_pipe = make_pipe(/*child_writes=*/true);
    if (!stdout_pipe) return std::unexpected(stdout_pipe.error());
    auto stdin_pipe = make_pipe(/*child_writes=*/false);
    if (!stdin_pipe) return std::unexpected(stdin_pipe.error());

    // As in track 4: the child inherits exactly its two pipe ends, nothing else.
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<std::byte> attr_buffer(attr_size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buffer.data());
    InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size);
    HANDLE inherit[2] = {stdin_pipe->theirs.h, stdout_pipe->theirs.h};
    UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr);

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = stdin_pipe->theirs.h;
    si.StartupInfo.hStdOutput = stdout_pipe->theirs.h;
    si.StartupInfo.hStdError = stdout_pipe->theirs.h;

    std::wstring cmd = quote_argument(exe.wstring());
    for (const auto& a : args) cmd += L" " + quote_argument(widen(a));

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                   &si.StartupInfo, &pi);
    const auto err = ok ? std::string{} : last_error_message("CreateProcessW");
    DeleteProcThreadAttributeList(attrs);
    if (!ok) return std::unexpected("cannot start " + exe.string() + ": " + err);
    CloseHandle(pi.hThread);
    // The child's ends close here (UniqueHandle): the child has its own copies.

    std::unique_ptr<AsyncChildProcess> p(new AsyncChildProcess(executor, pi.hProcess));
    p->in_.assign(stdin_pipe->ours.release());
    p->out_.assign(stdout_pipe->ours.release());
    return p;
}

void AsyncChildProcess::kill() {
    asio::error_code ignored;
    in_.close(ignored);
    out_.close(ignored);
    if (process_ && WaitForSingleObject(process_, 0) == WAIT_TIMEOUT) TerminateProcess(process_, 1);
}

AsyncChildProcess::~AsyncChildProcess() {
    kill();
    if (process_) {
        WaitForSingleObject(process_, 5000);
        CloseHandle(process_);
    }
}

#else
// ============================================================================
// POSIX: pipe2 + posix_spawnp, as in track 4.
// ============================================================================

std::expected<std::unique_ptr<AsyncChildProcess>, std::string> AsyncChildProcess::spawn(
    const asio::any_io_executor& executor, const std::filesystem::path& exe, const std::vector<std::string>& args) {
    // BEGIN SOLUTION(track5): Make two O_CLOEXEC pipes, posix_spawnp the child with them, close its ends, wrap ours in stream_descriptors.
    static std::once_flag sigpipe_once;
    std::call_once(sigpipe_once, [] { std::signal(SIGPIPE, SIG_IGN); });

    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) != 0) return std::unexpected(std::string("pipe: ") + std::strerror(errno));
    if (pipe2(out, O_CLOEXEC) != 0) {
        const int e = errno;
        close(in[0]);
        close(in[1]);
        return std::unexpected(std::string("pipe: ") + std::strerror(e));
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in[0], STDIN_FILENO);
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

    std::unique_ptr<AsyncChildProcess> p(new AsyncChildProcess(executor, pid));
    p->in_.assign(in[1]);    // Asio makes the descriptors non-blocking itself
    p->out_.assign(out[0]);
    return p;
    // STUB (void)executor; (void)exe; (void)args;
    // STUB return std::unexpected("AsyncChildProcess::spawn is not implemented yet");
    // END SOLUTION
}

void AsyncChildProcess::kill() {
    asio::error_code ignored;
    in_.close(ignored);
    out_.close(ignored);
    if (process_ > 0) {
        int status = 0;
        if (waitpid(process_, &status, WNOHANG) == 0) {
            ::kill(process_, SIGKILL);
            waitpid(process_, &status, 0);
        }
        process_ = -1;  // reaped: never signal this pid again (it may be reused)
    }
}

AsyncChildProcess::~AsyncChildProcess() { kill(); }

#endif

}  // namespace chess::async

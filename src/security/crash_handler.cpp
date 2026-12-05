#include "security/crash_handler.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// dbghelp.h needs windows.h first.
#include <dbghelp.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define CHESSCPP_HAS_BACKTRACE 1
#endif
#endif

namespace chess::security {

std::string crash_report_name(unsigned long pid) {
#ifdef _WIN32
    return "crash-" + std::to_string(pid) + ".dmp";
#else
    return "crash-" + std::to_string(pid) + ".txt";
#endif
}

namespace {

// Everything the handler needs is prepared at install time and kept in
// static storage: in the handler we may not allocate.
constexpr std::size_t MaxPath = 1024;

// Appends `s` to the fixed buffer; never overflows, always terminates.
template <class Char>
void append(Char* buf, std::size_t cap, const Char* s) {
    std::size_t n = 0;
    while (n < cap - 1 && buf[n]) ++n;
    while (n < cap - 1 && *s) buf[n++] = *s++;
    buf[n] = 0;
}

// Unsigned to decimal or hex text, into a caller's buffer (no printf).
template <class Char>
void format_number(Char* out, std::size_t cap, unsigned long long v, unsigned base) {
    Char tmp[32];
    std::size_t n = 0;
    do {
        const unsigned d = static_cast<unsigned>(v % base);
        tmp[n++] = static_cast<Char>(d < 10 ? '0' + d : 'a' + d - 10);
        v /= base;
    } while (v && n < sizeof(tmp) / sizeof(tmp[0]));
    std::size_t i = 0;
    while (n && i < cap - 1) out[i++] = tmp[--n];
    out[i] = 0;
}

}  // namespace

#ifdef _WIN32
// ============================================================================
// Windows: an unhandled-exception filter that writes a minidump.
// ============================================================================
namespace {

wchar_t g_dir[MaxPath];

LONG WINAPI write_minidump(EXCEPTION_POINTERS* info) {
    wchar_t path[MaxPath] = {};
    wchar_t pid[32];
    format_number(pid, 32, GetCurrentProcessId(), 10);
    append(path, MaxPath, g_dir);
    append(path, MaxPath, L"\\crash-");
    append(path, MaxPath, pid);
    append(path, MaxPath, L".dmp");

    const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = GetCurrentThreadId();
        mei.ExceptionPointers = info;
        mei.ClientPointers = FALSE;
        // Normal dump + thread info + the data segments: enough for a stack
        // trace and globals, small enough to attach to a bug report.
        const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithDataSegs);
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, &mei, nullptr, nullptr);
        CloseHandle(file);
    }
    return EXCEPTION_EXECUTE_HANDLER;  // terminate the process with the exception code
}

}  // namespace

std::expected<void, std::string> install_crash_handler(const std::filesystem::path& dir, std::string_view /*version*/) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return std::unexpected("crash directory does not exist: " + dir.string());
    const std::wstring w = std::filesystem::absolute(dir, ec).wstring();
    if (w.size() + 64 >= MaxPath) return std::unexpected("crash directory path is too long");
    wcsncpy_s(g_dir, w.c_str(), _TRUNCATE);
    SetUnhandledExceptionFilter(write_minidump);
    return {};
}

#else
// ============================================================================
// POSIX: sigaction on an alternate stack, async-signal-safe report.
// ============================================================================
namespace {

char g_dir[MaxPath];
char g_version[128];
alignas(16) unsigned char g_altstack[64 * 1024];  // SIGSTKSZ is no longer a constant in glibc 2.34+

constexpr int FatalSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};

[[maybe_unused]] const char* signal_name(int sig) {
    switch (sig) {
    case SIGSEGV: return "SIGSEGV";
    case SIGBUS: return "SIGBUS";
    case SIGILL: return "SIGILL";
    case SIGFPE: return "SIGFPE";
    case SIGABRT: return "SIGABRT";
    default: return "?";
    }
}

[[maybe_unused]] void write_str(int fd, const char* s) {
    std::size_t n = std::strlen(s);  // strlen is async-signal-safe (POSIX.1-2016)
    while (n > 0) {
        const ssize_t w = ::write(fd, s, n);
        if (w <= 0) return;
        s += w;
        n -= static_cast<std::size_t>(w);
    }
}

void on_fatal_signal(int sig, siginfo_t* info, void* /*context*/) {
    // BEGIN SOLUTION(track11): Async-signal-safe only: build "<dir>/crash-<pid>.txt" in a stack buffer, open() it, write the signal, address, version and a backtrace (backtrace_symbols_fd), close it, then re-raise the signal so the default action (core dump) still happens.
    char path[MaxPath] = {};
    char number[32];
    append(path, MaxPath, g_dir);
    append(path, MaxPath, "/crash-");
    format_number(number, sizeof(number), static_cast<unsigned long long>(::getpid()), 10);
    append(path, MaxPath, number);
    append(path, MaxPath, ".txt");

    const int fd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd >= 0) {
        write_str(fd, "ChessCpp crash report\nversion: ");
        write_str(fd, g_version);
        write_str(fd, "\nsignal: ");
        format_number(number, sizeof(number), static_cast<unsigned long long>(sig), 10);
        write_str(fd, number);
        write_str(fd, " (");
        write_str(fd, signal_name(sig));
        write_str(fd, ")\naddress: 0x");
        format_number(number, sizeof(number), reinterpret_cast<unsigned long long>(info ? info->si_addr : nullptr), 16);
        write_str(fd, number);
        write_str(fd, "\nbacktrace:\n");
#ifdef CHESSCPP_HAS_BACKTRACE
        void* frames[64];
        const int n = ::backtrace(frames, 64);
        ::backtrace_symbols_fd(frames, n, fd);  // writes straight to fd, no malloc
#endif
        ::close(fd);
        write_str(STDERR_FILENO, "fatal signal: crash report written to ");
        write_str(STDERR_FILENO, path);
        write_str(STDERR_FILENO, "\n");
    }
    // SA_RESETHAND put the default action back: re-raise to get it (and a
    // core dump, and the right exit status for whoever waits for us).
    ::raise(sig);
    // STUB (void)sig; (void)info;
    // END SOLUTION
}

}  // namespace

std::expected<void, std::string> install_crash_handler(const std::filesystem::path& dir, std::string_view version) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return std::unexpected("crash directory does not exist: " + dir.string());
    const std::string d = std::filesystem::absolute(dir, ec).string();
    if (d.size() + 64 >= MaxPath) return std::unexpected("crash directory path is too long");
    std::snprintf(g_dir, sizeof(g_dir), "%s", d.c_str());
    std::snprintf(g_version, sizeof(g_version), "%.*s", static_cast<int>(version.size()), version.data());

#ifdef CHESSCPP_HAS_BACKTRACE
    // The first backtrace() call loads libgcc_s (dlopen, malloc): do it now,
    // outside any signal handler.
    void* warmup[1];
    (void)::backtrace(warmup, 1);
#endif

    // An alternate stack: on a stack overflow the normal stack is gone.
    stack_t ss{};
    ss.ss_sp = g_altstack;
    ss.ss_size = sizeof(g_altstack);
    if (::sigaltstack(&ss, nullptr) != 0) return std::unexpected(std::string("sigaltstack: ") + std::strerror(errno));

    struct sigaction sa{};
    sa.sa_sigaction = on_fatal_signal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    for (const int sig : FatalSignals) {
        if (::sigaction(sig, &sa, nullptr) != 0) return std::unexpected(std::string("sigaction: ") + std::strerror(errno));
    }
    return {};
}

#endif

bool install_crash_handler_from_env(std::string_view version) {
    const char* dir = std::getenv("CHESSCPP_CRASH_DIR");
    if (!dir || !*dir) return false;
    if (auto ok = install_crash_handler(dir, version); !ok) {
        std::fprintf(stderr, "warning: crash reports disabled: %s\n", ok.error().c_str());
        return false;
    }
    return true;
}

}  // namespace chess::security

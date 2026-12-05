#include "daemon/log.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

namespace chess::daemon {

namespace {

std::atomic<LogStyle> g_style{LogStyle::Text};
std::atomic<int> g_max_level{static_cast<int>(LogLevel::Info)};

std::string_view level_word(LogLevel level) {
    switch (level) {
        case LogLevel::Error: return "error";
        case LogLevel::Warning: return "warning";
        case LogLevel::Notice: return "notice";
        case LogLevel::Info: return "info";
        case LogLevel::Debug: return "debug";
    }
    return "?";
}

}  // namespace

LogStyle detect_log_style() {
    // systemd sets JOURNAL_STREAM=<device>:<inode> of the stream it connected
    // to our stdout/stderr. Compare with fd 2: if we were started by systemd
    // but stderr was redirected elsewhere since, it no longer matches.
    const char* js = std::getenv("JOURNAL_STREAM");
    if (!js) return LogStyle::Text;
    unsigned long long dev = 0, ino = 0;
    if (std::sscanf(js, "%llu:%llu", &dev, &ino) != 2) return LogStyle::Text;
    struct stat st {};
    if (fstat(STDERR_FILENO, &st) != 0) return LogStyle::Text;
    return (st.st_dev == dev && st.st_ino == ino) ? LogStyle::Journal : LogStyle::Text;
}

void log_init(LogStyle style, LogLevel max_level) {
    g_style = style;
    g_max_level = static_cast<int>(max_level);
}

void log_message(LogLevel level, std::string_view message) {
    if (static_cast<int>(level) > g_max_level.load(std::memory_order_relaxed)) return;
    std::string line;
    if (g_style.load(std::memory_order_relaxed) == LogStyle::Journal) {
        // The journal adds its own timestamp, PID and unit name.
        line = std::format("<{}>{}", static_cast<int>(level), message);
    } else {
        const auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
        line = std::format("{:%FT%TZ} {}[{}] {}: {}", now, "chess_analyzerd", getpid(), level_word(level), message);
    }
    // One message is one line, even if the text contained newlines.
    for (auto& c : line) {
        if (c == '\n') c = ' ';
    }
    line.push_back('\n');
    // A single write: never interleaves with other threads' lines.
    const ssize_t n = ::write(STDERR_FILENO, line.data(), line.size());
    (void)n;  // nowhere to report a failure to log
}

}  // namespace chess::daemon

#pragma once
// Journald-friendly logging, no dependencies.
//
// Under systemd, stderr is connected to the journal. If a line starts with
// "<N>" (N = syslog priority, 3 = error ... 7 = debug), journald stores it
// with that priority and strips the prefix: `journalctl -p warning` then
// works. On a terminal we print a timestamp and a level word instead.
//
// Each message is written with a single write(2) of a whole line, so lines
// from different threads never interleave (writes to a pipe of at most
// PIPE_BUF = 4096 bytes are atomic).

#include <format>
#include <string_view>

namespace chess::daemon {

enum class LogLevel { Error = 3, Warning = 4, Notice = 5, Info = 6, Debug = 7 };
enum class LogStyle { Text, Journal };

// Journal if JOURNAL_STREAM names our stderr (what systemd sets), else Text.
LogStyle detect_log_style();
void log_init(LogStyle style, LogLevel max_level = LogLevel::Info);
void log_message(LogLevel level, std::string_view message);

template <typename... Args>
void log_error(std::format_string<Args...> f, Args&&... args) {
    log_message(LogLevel::Error, std::format(f, std::forward<Args>(args)...));
}
template <typename... Args>
void log_warning(std::format_string<Args...> f, Args&&... args) {
    log_message(LogLevel::Warning, std::format(f, std::forward<Args>(args)...));
}
template <typename... Args>
void log_info(std::format_string<Args...> f, Args&&... args) {
    log_message(LogLevel::Info, std::format(f, std::forward<Args>(args)...));
}
template <typename... Args>
void log_debug(std::format_string<Args...> f, Args&&... args) {
    log_message(LogLevel::Debug, std::format(f, std::forward<Args>(args)...));
}

}  // namespace chess::daemon

#pragma once
// Structured logs: one JSON object per line, so a log pipeline (Loki,
// Elasticsearch, `jq`) can filter on fields instead of grepping prose.
//
//   {"ts":"2026-12-05T10:00:00.123Z","level":"info","service":"chess_server",
//    "msg":"move","trace_id":"4bf9...","span_id":"00f0...","game_id":3,"uci":"e2e4"}
//
// The trace context (trace_id, span_id) is taken from the calling thread: a
// ScopedContext (or an active Span, trace.hpp) sets it, so every line written
// while handling one request carries the same trace_id without passing it
// through every function. That is how a request id is "propagated".
//
// Rules: messages are short and constant ("move", "db slow"); the variable
// parts go in fields. Never log secrets (passwords, session tokens).

#include <concepts>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <span>
#include <string>
#include <string_view>

namespace chess::ops {

enum class Level { Debug = 0, Info = 1, Warn = 2, Error = 3 };
enum class LogFormat { Json, Text };

std::string_view to_string(Level level);
bool parse_level(std::string_view text, Level& out);

// One key/value. The value is kept as JSON text (a quoted string, a number,
// true/false), so a line is built without any allocation per type.
struct Field {
    Field(std::string_view k, std::string_view v);
    Field(std::string_view k, const char* v) : Field(k, std::string_view(v)) {}
    Field(std::string_view k, const std::string& v) : Field(k, std::string_view(v)) {}
    Field(std::string_view k, double v);
    template <std::integral T>
    Field(std::string_view k, T v) : key(k), quoted(false) {
        if constexpr (std::same_as<T, bool>) value = v ? "true" : "false";
        else value = std::to_string(v);
    }

    std::string key;
    std::string value;  // raw text (unescaped for strings)
    bool quoted = true;
};

// Appends `text` to `out` as the inside of a JSON string (no quotes).
void append_json_escaped(std::string& out, std::string_view text);

// The trace context of the current thread.
struct TraceContext {
    std::string trace_id;  // 32 hex digits (W3C trace context); empty: none
    std::string span_id;   // 16 hex digits
};
const TraceContext& current_context();

// Sets the current thread's trace context for its lifetime, then restores the
// previous one. Never hold one across a co_await: the coroutine may resume
// on another thread.
class ScopedContext {
public:
    explicit ScopedContext(TraceContext context);
    ~ScopedContext();
    ScopedContext(const ScopedContext&) = delete;
    ScopedContext& operator=(const ScopedContext&) = delete;

private:
    TraceContext previous_;
};

class Logger {
public:
    using Sink = std::function<void(std::string_view line)>;  // gets a line without '\n'

    explicit Logger(Sink sink, LogFormat format = LogFormat::Json, Level min_level = Level::Info,
                    std::string service = "chess_server");

    static Sink stderr_sink();  // thread-safe, one write per line

    bool enabled(Level level) const { return level >= min_level_; }
    void set_level(Level level) { min_level_ = level; }
    LogFormat format() const { return format_; }

    void log(Level level, std::string_view msg, std::initializer_list<Field> fields = {}) {
        log(level, msg, std::span<const Field>(fields.begin(), fields.size()));
    }
    void log(Level level, std::string_view msg, std::span<const Field> fields);
    void debug(std::string_view msg, std::initializer_list<Field> fields = {}) { log(Level::Debug, msg, fields); }
    void info(std::string_view msg, std::initializer_list<Field> fields = {}) { log(Level::Info, msg, fields); }
    void warn(std::string_view msg, std::initializer_list<Field> fields = {}) { log(Level::Warn, msg, fields); }
    void error(std::string_view msg, std::initializer_list<Field> fields = {}) { log(Level::Error, msg, fields); }

    // The line log() would write (exposed for the tests and for span export).
    std::string format_line(Level level, std::string_view msg, std::span<const Field> fields) const;

private:
    Sink sink_;
    LogFormat format_;
    Level min_level_;
    std::string service_;
};

// A random id of `bytes` random bytes in lower-case hex (16 -> a trace id).
std::string random_id(std::size_t bytes);
bool is_hex_id(std::string_view id, std::size_t hex_digits);

}  // namespace chess::ops

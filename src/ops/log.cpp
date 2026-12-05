#include "ops/log.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <format>
#include <limits>
#include <random>
#include <utility>

namespace chess::ops {

std::string_view to_string(Level level) {
    switch (level) {
    case Level::Debug: return "debug";
    case Level::Info: return "info";
    case Level::Warn: return "warn";
    case Level::Error: return "error";
    }
    return "info";
}

bool parse_level(std::string_view text, Level& out) {
    for (const Level l : {Level::Debug, Level::Info, Level::Warn, Level::Error}) {
        if (text == to_string(l)) {
            out = l;
            return true;
        }
    }
    return false;
}

Field::Field(std::string_view k, std::string_view v) : key(k), value(v), quoted(true) {}

Field::Field(std::string_view k, double v) : key(k), quoted(false) {
    // JSON has no NaN or infinity: write them as strings.
    if (v != v || v == std::numeric_limits<double>::infinity() || v == -std::numeric_limits<double>::infinity()) {
        value = std::format("{}", v);
        quoted = true;
    } else {
        value = std::format("{}", v);
    }
}

void append_json_escaped(std::string& out, std::string_view text) {
    // BEGIN SOLUTION(track12): JSON string escaping: \" and \\, the short escapes \n \r \t \b \f, any other control character (< 0x20) as \u00XX; everything else (UTF-8 included) unchanged.
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        default:
            if (c < 0x20) out += std::format("\\u{:04x}", c);
            else out.push_back(ch);
        }
    }
    // STUB out.append(text);  // a quote or a newline in a value now breaks the line
    // END SOLUTION
}

namespace {
thread_local TraceContext tls_context;
}  // namespace

const TraceContext& current_context() { return tls_context; }

ScopedContext::ScopedContext(TraceContext context) : previous_(std::exchange(tls_context, std::move(context))) {}
ScopedContext::~ScopedContext() { tls_context = std::move(previous_); }

Logger::Logger(Sink sink, LogFormat format, Level min_level, std::string service)
    : sink_(std::move(sink)), format_(format), min_level_(min_level), service_(std::move(service)) {}

Logger::Sink Logger::stderr_sink() {
    return [](std::string_view line) {
        static std::mutex m;
        std::lock_guard lock(m);
        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fputc('\n', stderr);
        std::fflush(stderr);
    };
}

std::string Logger::format_line(Level level, std::string_view msg, std::initializer_list<Field> fields) const {
    const auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
    const TraceContext& ctx = current_context();
    std::string line;
    line.reserve(160);
    if (format_ == LogFormat::Text) {
        // For humans at a terminal: time, level, message, key=value...
        line = std::format("{:%H:%M:%S} {:<5} {}", now, to_string(level), msg);
        for (const auto& f : fields) {
            line += std::format(" {}={}", f.key, f.value);
        }
        if (!ctx.trace_id.empty()) line += " trace=" + ctx.trace_id.substr(0, 8);
        return line;
    }
    line += std::format(R"({{"ts":"{:%FT%TZ}","level":"{}","service":")", now, to_string(level));
    append_json_escaped(line, service_);
    line += R"(","msg":")";
    append_json_escaped(line, msg);
    line += '"';
    if (!ctx.trace_id.empty()) {
        line += R"(,"trace_id":")" + ctx.trace_id + '"';
        if (!ctx.span_id.empty()) line += R"(,"span_id":")" + ctx.span_id + '"';
    }
    for (const auto& f : fields) {
        line += ",\"";
        append_json_escaped(line, f.key);
        line += "\":";
        if (f.quoted) {
            line += '"';
            append_json_escaped(line, f.value);
            line += '"';
        } else {
            line += f.value;
        }
    }
    line += '}';
    return line;
}

void Logger::log(Level level, std::string_view msg, std::initializer_list<Field> fields) {
    if (!enabled(level) || !sink_) return;
    sink_(format_line(level, msg, fields));
}

std::string random_id(std::size_t bytes) {
    thread_local std::mt19937_64 rng{std::random_device{}() ^ static_cast<std::uint64_t>(
                                         std::chrono::steady_clock::now().time_since_epoch().count())};
    static constexpr std::array<char, 16> hex{'0', '1', '2', '3', '4', '5', '6', '7',
                                              '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    std::string out;
    out.reserve(bytes * 2);
    for (std::size_t i = 0; i < bytes; ++i) {
        const auto b = static_cast<unsigned>(rng() & 0xFF);
        out.push_back(hex[b >> 4]);
        out.push_back(hex[b & 0xF]);
    }
    if (out.find_first_not_of('0') == std::string::npos && !out.empty()) out.back() = '1';  // all-zero ids are invalid
    return out;
}

bool is_hex_id(std::string_view id, std::size_t hex_digits) {
    if (id.size() != hex_digits) return false;
    bool nonzero = false;
    for (const char c : id) {
        const bool digit = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!digit) return false;
        nonzero = nonzero || c != '0';
    }
    return nonzero;
}

}  // namespace chess::ops

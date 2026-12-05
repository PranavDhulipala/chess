#pragma once
// Tracing: a span is one timed step of handling a request ("move", "db.add_game"),
// with a trace id shared by every span of that request and a parent link, so
// a slow request can be broken down: where did the 300 ms go?
//
//   trace 4bf92f...  move (312 ms)
//                     └─ db.add_game (305 ms)      <- here
//
// Two implementations behind one interface:
// - OpenTelemetry (opentelemetry-cpp, when CMake finds it: Windows/vcpkg):
//   real OTel spans and ids, exported through an exporter of ours that writes
//   each finished span as a JSON log line (swap in the OTLP exporter to send
//   them to Jaeger/Tempo; that is configuration, not code);
// - a minimal built-in recorder (elsewhere) that does the same by hand.
// Either way, a finished span is one log line {"msg":"span","name":...,
// "duration_us":...} and is kept in a small ring for tests and /api/traces.
//
// Context propagation: an active Span sets the thread's TraceContext (log.hpp),
// so a span started inside it becomes its child and log lines written inside
// it carry its ids. Across the network the trace id travels in the request:
// Move.trace_id (protocol v2) or an HTTP `traceparent` / `x-request-id` header.

#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ops/log.hpp"

namespace chess::ops {

struct SpanRecord {
    std::string name;
    std::string trace_id;
    std::string span_id;
    std::string parent_id;  // empty for a root span
    std::chrono::system_clock::time_point start;
    std::chrono::microseconds duration{0};
    std::vector<std::pair<std::string, std::string>> attributes;
    bool error = false;
    std::string status;  // the error message, if any
};

// Where finished spans go: the log, and a ring of the most recent ones.
class SpanSink {
public:
    SpanSink(Logger* logger, std::size_t keep = 256) : logger_(logger), keep_(keep) {}
    void record(SpanRecord span);
    std::vector<SpanRecord> recent() const;
    std::uint64_t total() const;

private:
    Logger* logger_;
    std::size_t keep_;
    mutable std::mutex mutex_;
    std::deque<SpanRecord> recent_;
    std::uint64_t total_ = 0;
};

class Tracer;

class Span {
public:
    Span() = default;  // an inactive span: every call is a no-op
    Span(Span&&) noexcept;
    Span& operator=(Span&&) noexcept;
    ~Span();  // ends the span if still open

    void set_attribute(std::string_view key, std::string_view value);
    void set_attribute(std::string_view key, std::int64_t value);
    void set_error(std::string_view message);
    void end();

    bool active() const { return impl_ != nullptr; }
    const std::string& trace_id() const;
    const std::string& span_id() const;

    struct Impl;  // per backend

private:
    friend class Tracer;
    explicit Span(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

class Tracer {
public:
    virtual ~Tracer() = default;

    // OpenTelemetry if it was found at build time, else the built-in recorder.
    static std::unique_ptr<Tracer> create(SpanSink& sink, std::string service = "chess_server");
    static std::unique_ptr<Tracer> create_builtin(SpanSink& sink);
    static std::string_view backend();  // "opentelemetry" or "builtin"

    // Starts a span, child of the current thread's span if there is one. A
    // root span joins `trace_id` when it is a valid 32-hex-digit id (from the
    // client), else starts a new trace. The span becomes the thread's current
    // context until it ends (end it on the thread that started it).
    Span start(std::string_view name, std::string_view trace_id = {});

    void set_enabled(bool on) { enabled_ = on; }
    bool enabled() const { return enabled_; }

protected:
    virtual std::unique_ptr<Span::Impl> start_impl(std::string_view name, const TraceContext& parent,
                                                   std::string_view trace_id) = 0;

private:
    bool enabled_ = true;
};

// The common part of every backend's span: the ids, the attributes, and the
// thread context it installs while open.
struct Span::Impl {
    virtual ~Impl() = default;
    virtual void finish(SpanRecord& record) = 0;  // backend: end the span, fill/export the record

    SpanRecord record;
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    std::unique_ptr<ScopedContext> scope;  // the thread's context while the span is open
    bool ended = false;
};

}  // namespace chess::ops

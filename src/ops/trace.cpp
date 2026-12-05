// Spans (common part), the span sink, and the built-in tracer. The
// OpenTelemetry tracer is in trace_otel.cpp.

#include "ops/trace.hpp"

#include <format>

namespace chess::ops {

// --- SpanSink -----------------------------------------------------------------

void SpanSink::record(SpanRecord span) {
    if (logger_ && logger_->enabled(Level::Info)) {
        std::vector<Field> fields;
        fields.reserve(4 + span.attributes.size());
        fields.emplace_back("name", span.name);
        fields.emplace_back("duration_us", static_cast<std::int64_t>(span.duration.count()));
        if (!span.parent_id.empty()) fields.emplace_back("parent_id", span.parent_id);
        if (span.error) fields.emplace_back("error", span.status);
        for (const auto& [k, v] : span.attributes) fields.emplace_back(k, v);
        // Log the line in the span's own context, so it carries its ids.
        ScopedContext ctx({span.trace_id, span.span_id});
        logger_->log(span.error ? Level::Warn : Level::Info, "span", fields);
    }
    std::lock_guard lock(mutex_);
    ++total_;
    recent_.push_back(std::move(span));
    while (recent_.size() > keep_) recent_.pop_front();
}

std::vector<SpanRecord> SpanSink::recent() const {
    std::lock_guard lock(mutex_);
    return {recent_.begin(), recent_.end()};
}

std::uint64_t SpanSink::total() const {
    std::lock_guard lock(mutex_);
    return total_;
}

// --- Span ---------------------------------------------------------------------

Span::Span(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Span::Span(Span&&) noexcept = default;
Span& Span::operator=(Span&& other) noexcept {
    if (this != &other) {
        end();
        impl_ = std::move(other.impl_);
    }
    return *this;
}
Span::~Span() { end(); }

void Span::set_attribute(std::string_view key, std::string_view value) {
    if (impl_) impl_->record.attributes.emplace_back(key, value);
}
void Span::set_attribute(std::string_view key, std::int64_t value) {
    if (impl_) impl_->record.attributes.emplace_back(key, std::to_string(value));
}
void Span::set_error(std::string_view message) {
    if (!impl_) return;
    impl_->record.error = true;
    impl_->record.status = message;
}

void Span::end() {
    if (!impl_ || impl_->ended) return;
    // BEGIN SOLUTION(track12): End a span once: measure the duration (steady clock), restore the thread's previous trace context (reset `scope`), then hand the record to the backend (finish).
    impl_->ended = true;
    impl_->record.duration =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - impl_->started);
    impl_->scope.reset();
    impl_->finish(impl_->record);
    // STUB impl_->ended = true;  // never exported, and the thread keeps this span as its context
    // END SOLUTION
}

namespace {
const std::string empty;
}
const std::string& Span::trace_id() const { return impl_ ? impl_->record.trace_id : empty; }
const std::string& Span::span_id() const { return impl_ ? impl_->record.span_id : empty; }

// --- Tracer -------------------------------------------------------------------

Span Tracer::start(std::string_view name, std::string_view trace_id) {
    if (!enabled_) return Span{};
    const TraceContext parent = current_context();
    auto impl = start_impl(name, parent, trace_id);
    if (!impl) return Span{};
    impl->record.name = name;
    impl->record.start = std::chrono::system_clock::now();
    impl->started = std::chrono::steady_clock::now();
    impl->scope = std::make_unique<ScopedContext>(TraceContext{impl->record.trace_id, impl->record.span_id});
    return Span(std::move(impl));
}

namespace {

struct BuiltinSpan final : Span::Impl {
    explicit BuiltinSpan(SpanSink& s) : sink(s) {}
    void finish(SpanRecord& r) override { sink.record(r); }
    SpanSink& sink;
};

class BuiltinTracer final : public Tracer {
public:
    explicit BuiltinTracer(SpanSink& sink) : sink_(sink) {}

protected:
    std::unique_ptr<Span::Impl> start_impl(std::string_view, const TraceContext& parent, std::string_view trace_id) override {
        auto s = std::make_unique<BuiltinSpan>(sink_);
        if (!parent.trace_id.empty()) {
            s->record.trace_id = parent.trace_id;  // a child: same trace
            s->record.parent_id = parent.span_id;
        } else {
            // A root: join the caller's trace if it sent a valid id.
            s->record.trace_id = is_hex_id(trace_id, 32) ? std::string(trace_id) : random_id(16);
        }
        s->record.span_id = random_id(8);
        return s;
    }

private:
    SpanSink& sink_;
};

}  // namespace

std::unique_ptr<Tracer> Tracer::create_builtin(SpanSink& sink) { return std::make_unique<BuiltinTracer>(sink); }

#ifndef CHESSCPP_HAS_OTEL
std::unique_ptr<Tracer> Tracer::create(SpanSink& sink, std::string) { return create_builtin(sink); }
std::string_view Tracer::backend() { return "builtin"; }
#endif

}  // namespace chess::ops

// The OpenTelemetry tracer (built only when opentelemetry-cpp is found).
//
// Spans are real OTel spans from an SDK TracerProvider. Finished spans go
// through a SimpleSpanProcessor to LogSpanExporter, which turns each one into
// our SpanRecord and hands it to the SpanSink (a JSON log line + the ring).
// To ship spans to a collector instead, replace the exporter with
// opentelemetry::exporter::otlp::OtlpHttpExporter: nothing else changes.

#include "ops/trace.hpp"

#include <array>
#include <cstring>

#include <opentelemetry/sdk/trace/exporter.h>
#include <opentelemetry/sdk/trace/simple_processor_factory.h>
#include <opentelemetry/sdk/trace/span_data.h>
#include <opentelemetry/sdk/trace/tracer_provider.h>
#include <opentelemetry/sdk/trace/tracer_provider_factory.h>
#include <opentelemetry/trace/provider.h>
#include <opentelemetry/trace/span_context.h>

namespace chess::ops {

namespace {

namespace otel = opentelemetry;
namespace sdktrace = opentelemetry::sdk::trace;

template <std::size_t N>
std::string hex(const otel::nostd::span<const std::uint8_t, N>& id) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(2 * N);
    for (const auto b : id) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0xF]);
    }
    return out;
}
std::string hex(const otel::trace::TraceId& id) { return hex(id.Id()); }
std::string hex(const otel::trace::SpanId& id) { return hex(id.Id()); }

template <std::size_t N>
std::array<std::uint8_t, N> from_hex(std::string_view text) {
    std::array<std::uint8_t, N> out{};
    auto nibble = [](char c) { return static_cast<std::uint8_t>(c <= '9' ? c - '0' : c - 'a' + 10); };
    for (std::size_t i = 0; i < N && 2 * i + 1 < text.size(); ++i) {
        out[i] = static_cast<std::uint8_t>((nibble(text[2 * i]) << 4) | nibble(text[2 * i + 1]));
    }
    return out;
}

std::string attribute_text(const otel::sdk::common::OwnedAttributeValue& v) {
    if (const auto* s = otel::nostd::get_if<std::string>(&v)) return *s;
    if (const auto* i = otel::nostd::get_if<std::int64_t>(&v)) return std::to_string(*i);
    if (const auto* i = otel::nostd::get_if<std::int32_t>(&v)) return std::to_string(*i);
    if (const auto* b = otel::nostd::get_if<bool>(&v)) return *b ? "true" : "false";
    if (const auto* d = otel::nostd::get_if<double>(&v)) return std::to_string(*d);
    return "?";
}

class LogSpanExporter final : public sdktrace::SpanExporter {
public:
    explicit LogSpanExporter(SpanSink& sink) : sink_(sink) {}

    std::unique_ptr<sdktrace::Recordable> MakeRecordable() noexcept override { return std::make_unique<sdktrace::SpanData>(); }

    otel::sdk::common::ExportResult Export(const otel::nostd::span<std::unique_ptr<sdktrace::Recordable>>& spans) noexcept override {
        for (auto& recordable : spans) {
            auto* data = dynamic_cast<sdktrace::SpanData*>(recordable.get());
            if (!data) continue;
            SpanRecord r;
            r.name = std::string(data->GetName());
            r.trace_id = hex(data->GetTraceId());
            r.span_id = hex(data->GetSpanId());
            if (data->GetParentSpanId().IsValid()) r.parent_id = hex(data->GetParentSpanId());
            r.start = std::chrono::system_clock::time_point(
                std::chrono::duration_cast<std::chrono::system_clock::duration>(data->GetStartTime().time_since_epoch()));
            r.duration = std::chrono::duration_cast<std::chrono::microseconds>(data->GetDuration());
            r.error = data->GetStatus() == otel::trace::StatusCode::kError;
            r.status = std::string(data->GetDescription());
            for (const auto& [k, v] : data->GetAttributes()) r.attributes.emplace_back(k, attribute_text(v));
            try {
                sink_.record(std::move(r));
            } catch (...) {
                return otel::sdk::common::ExportResult::kFailure;  // never throw through the SDK
            }
        }
        return otel::sdk::common::ExportResult::kSuccess;
    }
    bool ForceFlush(std::chrono::microseconds) noexcept override { return true; }
    bool Shutdown(std::chrono::microseconds) noexcept override { return true; }

private:
    SpanSink& sink_;
};

struct OtelSpan final : Span::Impl {
    otel::nostd::shared_ptr<otel::trace::Span> span;
    void finish(SpanRecord& r) override {
        for (const auto& [k, v] : r.attributes) span->SetAttribute(k, v);
        if (r.error) span->SetStatus(otel::trace::StatusCode::kError, r.status);
        span->End();  // -> SimpleSpanProcessor -> LogSpanExporter -> SpanSink
    }
};

class OtelTracer final : public Tracer {
public:
    OtelTracer(SpanSink& sink, const std::string& service) {
        auto exporter = std::make_unique<LogSpanExporter>(sink);
        auto processor = sdktrace::SimpleSpanProcessorFactory::Create(std::move(exporter));
        provider_ = sdktrace::TracerProviderFactory::Create(std::move(processor));
        tracer_ = provider_->GetTracer(service, "1");
    }
    ~OtelTracer() override { provider_->Shutdown(); }

protected:
    std::unique_ptr<Span::Impl> start_impl(std::string_view name, const TraceContext& parent, std::string_view trace_id) override {
        otel::trace::StartSpanOptions options;
        // Our context is the source of truth for the parent (it also carries
        // ids from the network); give it to OTel as the parent span context.
        std::string parent_trace = parent.trace_id;
        std::string parent_span = parent.span_id;
        if (parent_trace.empty() && is_hex_id(trace_id, 32)) {
            parent_trace = std::string(trace_id);  // join the client's trace: a remote parent
            parent_span = random_id(8);
        }
        if (is_hex_id(parent_trace, 32) && is_hex_id(parent_span, 16)) {
            const auto t = from_hex<16>(parent_trace);
            const auto s = from_hex<8>(parent_span);
            options.parent = otel::trace::SpanContext(otel::trace::TraceId(t), otel::trace::SpanId(s),
                                                      otel::trace::TraceFlags(otel::trace::TraceFlags::kIsSampled),
                                                      /*is_remote=*/parent.trace_id.empty());
        } else {
            options.parent = otel::trace::SpanContext::GetInvalid();  // a new trace
        }
        auto impl = std::make_unique<OtelSpan>();
        impl->span = tracer_->StartSpan(otel::nostd::string_view(name.data(), name.size()), options);
        const auto ctx = impl->span->GetContext();
        impl->record.trace_id = hex(ctx.trace_id());
        impl->record.span_id = hex(ctx.span_id());
        if (!parent.trace_id.empty()) impl->record.parent_id = parent.span_id;
        return impl;
    }

private:
    std::unique_ptr<sdktrace::TracerProvider> provider_;
    otel::nostd::shared_ptr<otel::trace::Tracer> tracer_;
};

}  // namespace

std::unique_ptr<Tracer> Tracer::create(SpanSink& sink, std::string service) {
    return std::make_unique<OtelTracer>(sink, service);
}
std::string_view Tracer::backend() { return "opentelemetry"; }

}  // namespace chess::ops

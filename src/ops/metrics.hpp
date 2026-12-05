#pragma once
// Metrics: counters, gauges and histograms, exposed in the Prometheus text
// format (GET /metrics on chess_server). Prometheus scrapes the text every few
// seconds; rates (moves/s), ratios (error rate) and quantiles (p99 latency)
// are computed there, from these raw numbers.
//
//   # HELP chess_moves_total Moves played.
//   # TYPE chess_moves_total counter
//   chess_moves_total 1234
//   # TYPE chess_move_latency_seconds histogram
//   chess_move_latency_seconds_bucket{le="0.005"} 1200     <- cumulative: <= 5 ms
//   chess_move_latency_seconds_bucket{le="+Inf"} 1234
//   chess_move_latency_seconds_sum 2.81
//   chess_move_latency_seconds_count 1234
//
// Kinds:
// - Counter: only goes up (restarts reset it; rate() handles that). Totals.
// - Gauge: goes up and down. Current state: connections, games in progress.
// - Histogram: counts observations into fixed buckets. Quantiles are
//   estimated from the buckets, so choose bounds around your SLO (50 ms).
//   Unlike a precomputed p99, buckets can be summed across servers.
//
// Two implementations behind one interface: prometheus-cpp when CMake finds
// it (Windows, vcpkg), else a small built-in registry (Linux, here). The tests
// run against whichever was built. Every update is lock-free (atomics); only
// creating a series and rendering take a mutex.
//
// Labels: keep them few and bounded (an error code: yes; a user name: never,
// each value is a new time series).

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chess::ops {

using Labels = std::vector<std::pair<std::string, std::string>>;

class Counter {
public:
    virtual ~Counter() = default;
    virtual void inc(double amount = 1) = 0;  // amount >= 0
    virtual double value() const = 0;
};

class Gauge {
public:
    virtual ~Gauge() = default;
    virtual void set(double value) = 0;
    virtual void inc(double amount = 1) = 0;
    virtual void dec(double amount = 1) = 0;
    virtual double value() const = 0;
};

class Histogram {
public:
    virtual ~Histogram() = default;
    virtual void observe(double value) = 0;
    virtual std::uint64_t count() const = 0;
    virtual double sum() const = 0;
};

// Latency buckets in seconds: 0.5 ms .. 2.5 s, dense around the 50 ms SLO.
const std::vector<double>& latency_buckets();

class MetricsRegistry {
public:
    virtual ~MetricsRegistry() = default;

    // The built-in registry, or prometheus-cpp's if it was found at build time.
    static std::unique_ptr<MetricsRegistry> create();
    static std::unique_ptr<MetricsRegistry> create_builtin();
    static std::string_view backend();  // "prometheus-cpp" or "builtin"

    // Get or create a series. The reference stays valid as long as the
    // registry lives: look it up once, keep it, update it often.
    virtual Counter& counter(const std::string& name, const std::string& help, const Labels& labels = {}) = 0;
    virtual Gauge& gauge(const std::string& name, const std::string& help, const Labels& labels = {}) = 0;
    virtual Histogram& histogram(const std::string& name, const std::string& help, const std::vector<double>& buckets,
                                 const Labels& labels = {}) = 0;

    // Everything, in the Prometheus text exposition format 0.0.4.
    virtual std::string render() const = 0;
};

// The content type to serve render() with.
inline constexpr std::string_view PrometheusContentType = "text/plain; version=0.0.4; charset=utf-8";

// Reads one sample from exposition text: `name{labels} value`. `labels` is
// matched exactly as written between the braces (empty: no braces). For
// tests and for chess_load's server-side view.
std::optional<double> find_sample(std::string_view text, std::string_view name, std::string_view labels = {});

}  // namespace chess::ops

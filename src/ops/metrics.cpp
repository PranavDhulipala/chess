// The built-in metrics registry (used when prometheus-cpp is not found), the
// backend switch, and the exposition-text reader.

#include "ops/metrics.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>

namespace chess::ops {

const std::vector<double>& latency_buckets() {
    static const std::vector<double> buckets{0.0005, 0.001, 0.0025, 0.005, 0.01, 0.025, 0.05, 0.1, 0.25, 0.5, 1.0, 2.5};
    return buckets;
}

namespace {

// atomic<double> has no fetch_add before C++20 on every library; a CAS loop
// works everywhere and is just as lock-free.
void atomic_add(std::atomic<double>& a, double delta) {
    double old = a.load(std::memory_order_relaxed);
    while (!a.compare_exchange_weak(old, old + delta, std::memory_order_relaxed)) {
    }
}

// Prometheus number format: shortest round-trip text, +Inf/-Inf/NaN spelled out.
std::string number(double v) {
    if (std::isnan(v)) return "NaN";
    if (std::isinf(v)) return v > 0 ? "+Inf" : "-Inf";
    return std::format("{}", v);
}

std::string escape_label(std::string_view v) {
    std::string out;
    for (const char c : v) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else out.push_back(c);
    }
    return out;
}

std::string label_text(const Labels& labels, std::string_view extra_key = {}, std::string_view extra_value = {}) {
    std::string out;
    for (const auto& [k, v] : labels) {
        if (!out.empty()) out += ',';
        out += std::format("{}=\"{}\"", k, escape_label(v));
    }
    if (!extra_key.empty()) {
        if (!out.empty()) out += ',';
        out += std::format("{}=\"{}\"", extra_key, extra_value);
    }
    return out.empty() ? out : "{" + out + "}";
}

class BuiltinCounter final : public Counter {
public:
    void inc(double amount) override {
        if (amount < 0) return;  // counters never go down
        atomic_add(value_, amount);
    }
    double value() const override { return value_.load(std::memory_order_relaxed); }

private:
    std::atomic<double> value_{0};
};

class BuiltinGauge final : public Gauge {
public:
    void set(double v) override { value_.store(v, std::memory_order_relaxed); }
    void inc(double amount) override { atomic_add(value_, amount); }
    void dec(double amount) override { atomic_add(value_, -amount); }
    double value() const override { return value_.load(std::memory_order_relaxed); }

private:
    std::atomic<double> value_{0};
};

class BuiltinHistogram final : public Histogram {
public:
    explicit BuiltinHistogram(std::vector<double> bounds)
        : bounds_(std::move(bounds)), counts_(std::make_unique<std::atomic<std::uint64_t>[]>(bounds_.size() + 1)) {
        if (!std::is_sorted(bounds_.begin(), bounds_.end())) throw std::invalid_argument("histogram buckets must be sorted");
    }

    void observe(double v) override {
        // BEGIN SOLUTION(track12): Count `v` in the first bucket whose upper bound is >= v (Prometheus buckets are "less or equal"); values above every bound go to the last slot (+Inf). Then add to the sum and the count.
        const auto it = std::lower_bound(bounds_.begin(), bounds_.end(), v);
        const auto slot = static_cast<std::size_t>(it - bounds_.begin());
        counts_[slot].fetch_add(1, std::memory_order_relaxed);
        atomic_add(sum_, v);
        count_.fetch_add(1, std::memory_order_relaxed);
        // STUB (void)v;
        // END SOLUTION
    }
    std::uint64_t count() const override { return count_.load(std::memory_order_relaxed); }
    double sum() const override { return sum_.load(std::memory_order_relaxed); }

    // Appends the _bucket, _sum and _count lines.
    void render(std::string& out, const std::string& name, const Labels& labels) const {
        // BEGIN SOLUTION(track12): Exposition: buckets are *cumulative* (le="0.05" counts everything <= 50 ms), one line per bound plus le="+Inf" (== _count), then _sum and _count.
        std::uint64_t cumulative = 0;
        for (std::size_t i = 0; i <= bounds_.size(); ++i) {
            cumulative += counts_[i].load(std::memory_order_relaxed);
            const std::string le = i < bounds_.size() ? number(bounds_[i]) : "+Inf";
            out += std::format("{}_bucket{} {}\n", name, label_text(labels, "le", le), cumulative);
        }
        out += std::format("{}_sum{} {}\n", name, label_text(labels), number(sum()));
        out += std::format("{}_count{} {}\n", name, label_text(labels), cumulative);
        // STUB (void)out; (void)name; (void)labels;
        // END SOLUTION
    }

private:
    std::vector<double> bounds_;
    std::unique_ptr<std::atomic<std::uint64_t>[]> counts_;  // per bucket, not cumulative; [size] is +Inf
    std::atomic<double> sum_{0};
    std::atomic<std::uint64_t> count_{0};
};

class BuiltinRegistry final : public MetricsRegistry {
public:
    Counter& counter(const std::string& name, const std::string& help, const Labels& labels) override {
        std::lock_guard lock(mutex_);
        Series& s = series(name, help, "counter", labels);
        if (!s.counter) s.counter = std::make_unique<BuiltinCounter>();
        return *s.counter;
    }
    Gauge& gauge(const std::string& name, const std::string& help, const Labels& labels) override {
        std::lock_guard lock(mutex_);
        Series& s = series(name, help, "gauge", labels);
        if (!s.gauge) s.gauge = std::make_unique<BuiltinGauge>();
        return *s.gauge;
    }
    Histogram& histogram(const std::string& name, const std::string& help, const std::vector<double>& buckets,
                         const Labels& labels) override {
        std::lock_guard lock(mutex_);
        Series& s = series(name, help, "histogram", labels);
        if (!s.histogram) s.histogram = std::make_unique<BuiltinHistogram>(buckets);
        return *s.histogram;
    }

    std::string render() const override {
        std::lock_guard lock(mutex_);
        std::string out;
        for (const auto& [name, family] : families_) {
            out += std::format("# HELP {} {}\n# TYPE {} {}\n", name, family.help, name, family.type);
            for (const auto& [key, s] : family.series) {
                if (s.counter) out += std::format("{}{} {}\n", name, label_text(s.labels), number(s.counter->value()));
                if (s.gauge) out += std::format("{}{} {}\n", name, label_text(s.labels), number(s.gauge->value()));
                if (s.histogram) s.histogram->render(out, name, s.labels);
            }
        }
        return out;
    }

private:
    struct Series {
        Labels labels;
        std::unique_ptr<BuiltinCounter> counter;
        std::unique_ptr<BuiltinGauge> gauge;
        std::unique_ptr<BuiltinHistogram> histogram;
    };
    struct Family {
        std::string help;
        std::string type;
        std::map<std::string, Series> series;  // by label text
    };

    // Caller holds mutex_. One name keeps one type for its whole life.
    Series& series(const std::string& name, const std::string& help, const char* type, const Labels& labels) {
        Family& f = families_[name];
        if (f.type.empty()) {
            f.type = type;
            f.help = help;
        } else if (f.type != type) {
            throw std::logic_error(std::format("metric {} is a {}, not a {}", name, f.type, type));
        }
        Series& s = f.series[label_text(labels)];
        if (s.labels.empty()) s.labels = labels;
        return s;
    }

    mutable std::mutex mutex_;
    std::map<std::string, Family> families_;  // sorted: stable output
};

}  // namespace

std::unique_ptr<MetricsRegistry> MetricsRegistry::create_builtin() { return std::make_unique<BuiltinRegistry>(); }

#ifndef CHESSCPP_HAS_PROMETHEUS
std::unique_ptr<MetricsRegistry> MetricsRegistry::create() { return create_builtin(); }
std::string_view MetricsRegistry::backend() { return "builtin"; }
#endif

namespace {
// `k="v",k2="v2"` -> sorted pairs (values unescaped).
std::optional<Labels> parse_labels(std::string_view s) {
    Labels out;
    std::size_t i = 0;
    while (i < s.size()) {
        const auto eq = s.find('=', i);
        if (eq == std::string_view::npos || eq + 1 >= s.size() || s[eq + 1] != '"') return std::nullopt;
        std::string key(s.substr(i, eq - i));
        std::string value;
        std::size_t j = eq + 2;
        for (; j < s.size() && s[j] != '"'; ++j) {
            if (s[j] == '\\' && j + 1 < s.size()) {
                ++j;
                value.push_back(s[j] == 'n' ? '\n' : s[j]);
            } else {
                value.push_back(s[j]);
            }
        }
        if (j >= s.size()) return std::nullopt;
        out.emplace_back(std::move(key), std::move(value));
        i = j + 1;
        if (i < s.size() && s[i] == ',') ++i;
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::optional<double> parse_number(std::string_view s) {
    if (s == "+Inf" || s == "Inf") return std::numeric_limits<double>::infinity();
    if (s == "-Inf") return -std::numeric_limits<double>::infinity();
    double v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{}) return std::nullopt;
    (void)p;
    return v;
}

// Label values equal as text, or as numbers ("0.05" == "0.050000").
bool same_labels(const Labels& a, const Labels& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].first != b[i].first) return false;
        if (a[i].second == b[i].second) continue;
        const auto x = parse_number(a[i].second);
        const auto y = parse_number(b[i].second);
        if (!x || !y || *x != *y) return false;
    }
    return true;
}
}  // namespace

std::optional<double> find_sample(std::string_view text, std::string_view name, std::string_view labels) {
    const auto wanted = parse_labels(labels);
    if (!wanted) return std::nullopt;
    std::size_t pos = 0;
    while (pos < text.size()) {
        auto end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        if (line.empty() || line[0] == '#' || !line.starts_with(name)) continue;
        std::string_view rest = line.substr(name.size());
        Labels have;
        if (!rest.empty() && rest[0] == '{') {
            const auto close = rest.find('}');
            if (close == std::string_view::npos) continue;
            auto parsed = parse_labels(rest.substr(1, close - 1));
            if (!parsed) continue;
            have = std::move(*parsed);
            rest = rest.substr(close + 1);
        }
        if (rest.empty() || rest[0] != ' ') continue;  // a longer name with the same prefix
        if (!same_labels(have, *wanted)) continue;
        rest.remove_prefix(1);
        if (const auto sp = rest.find(' '); sp != std::string_view::npos) rest = rest.substr(0, sp);  // a timestamp
        return parse_number(rest);
    }
    return std::nullopt;
}

}  // namespace chess::ops

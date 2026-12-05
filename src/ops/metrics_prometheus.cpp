// The prometheus-cpp backend of MetricsRegistry (built only when CMake finds
// prometheus-cpp). Same interface, same exposition text, someone else's code:
// families, label sets and the text serializer come from the library.

#include "ops/metrics.hpp"

#include <format>
#include <map>
#include <mutex>
#include <stdexcept>

#include <prometheus/counter.h>
#include <prometheus/gauge.h>
#include <prometheus/histogram.h>
#include <prometheus/registry.h>
#include <prometheus/text_serializer.h>

namespace chess::ops {

namespace {

std::map<std::string, std::string> to_map(const Labels& labels) { return {labels.begin(), labels.end()}; }

class PromCounter final : public Counter {
public:
    explicit PromCounter(prometheus::Counter& c) : c_(c) {}
    void inc(double amount) override {
        if (amount >= 0) c_.Increment(amount);
    }
    double value() const override { return c_.Value(); }

private:
    prometheus::Counter& c_;
};

class PromGauge final : public Gauge {
public:
    explicit PromGauge(prometheus::Gauge& g) : g_(g) {}
    void set(double v) override { g_.Set(v); }
    void inc(double amount) override { g_.Increment(amount); }
    void dec(double amount) override { g_.Decrement(amount); }
    double value() const override { return g_.Value(); }

private:
    prometheus::Gauge& g_;
};

class PromHistogram final : public Histogram {
public:
    explicit PromHistogram(prometheus::Histogram& h) : h_(h) {}
    void observe(double v) override { h_.Observe(v); }
    std::uint64_t count() const override { return h_.Collect().histogram.sample_count; }
    double sum() const override { return h_.Collect().histogram.sample_sum; }

private:
    prometheus::Histogram& h_;
};

class PromRegistry final : public MetricsRegistry {
public:
    Counter& counter(const std::string& name, const std::string& help, const Labels& labels) override {
        std::lock_guard lock(mutex_);
        auto& family = get_family<prometheus::Counter>(counters_, name, help, "counter",
                                                       [&] { return &prometheus::BuildCounter().Name(name).Help(help).Register(*registry_); });
        return wrap(counter_wrappers_, name, labels, family->Add(to_map(labels)));
    }
    Gauge& gauge(const std::string& name, const std::string& help, const Labels& labels) override {
        std::lock_guard lock(mutex_);
        auto& family = get_family<prometheus::Gauge>(gauges_, name, help, "gauge",
                                                     [&] { return &prometheus::BuildGauge().Name(name).Help(help).Register(*registry_); });
        return wrap(gauge_wrappers_, name, labels, family->Add(to_map(labels)));
    }
    Histogram& histogram(const std::string& name, const std::string& help, const std::vector<double>& buckets,
                         const Labels& labels) override {
        std::lock_guard lock(mutex_);
        auto& family = get_family<prometheus::Histogram>(
            histograms_, name, help, "histogram",
            [&] { return &prometheus::BuildHistogram().Name(name).Help(help).Register(*registry_); });
        return wrap(histogram_wrappers_, name, labels, family->Add(to_map(labels), prometheus::Histogram::BucketBoundaries(buckets)));
    }

    std::string render() const override {
        return prometheus::TextSerializer().Serialize(registry_->Collect());
    }

private:
    template <typename M, typename Make>
    prometheus::Family<M>*& get_family(std::map<std::string, prometheus::Family<M>*>& families, const std::string& name,
                                       const std::string&, const char* type, Make make) {
        if (const auto t = types_.find(name); t != types_.end() && t->second != type) {
            throw std::logic_error(std::format("metric {} is a {}, not a {}", name, t->second, type));
        }
        types_[name] = type;
        auto& slot = families[name];
        if (!slot) slot = make();
        return slot;
    }

    // One wrapper object per series, owned here; Add() returns the same
    // series for the same labels, so does this.
    template <typename W, typename M>
    W& wrap(std::map<std::string, std::unique_ptr<W>>& wrappers, const std::string& name, const Labels& labels, M& metric) {
        std::string key = name;
        for (const auto& [k, v] : to_map(labels)) key += std::format("|{}={}", k, v);
        auto& slot = wrappers[key];
        if (!slot) slot = std::make_unique<W>(metric);
        return *slot;
    }

    std::shared_ptr<prometheus::Registry> registry_ = std::make_shared<prometheus::Registry>();
    std::mutex mutex_;
    std::map<std::string, std::string> types_;
    std::map<std::string, prometheus::Family<prometheus::Counter>*> counters_;
    std::map<std::string, prometheus::Family<prometheus::Gauge>*> gauges_;
    std::map<std::string, prometheus::Family<prometheus::Histogram>*> histograms_;
    std::map<std::string, std::unique_ptr<PromCounter>> counter_wrappers_;
    std::map<std::string, std::unique_ptr<PromGauge>> gauge_wrappers_;
    std::map<std::string, std::unique_ptr<PromHistogram>> histogram_wrappers_;
};

}  // namespace

std::unique_ptr<MetricsRegistry> MetricsRegistry::create() { return std::make_unique<PromRegistry>(); }
std::string_view MetricsRegistry::backend() { return "prometheus-cpp"; }

}  // namespace chess::ops

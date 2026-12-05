// Track 12, part 2: the operations library (src/ops), piece by piece.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>

#include "engine/fake_engine.hpp"
#include "engine/uci_engine.hpp"
#include "ops/config.hpp"
#include "ops/engine_monitor.hpp"
#include "ops/flags.hpp"
#include "ops/health.hpp"
#include "ops/instrumented_repository.hpp"
#include "ops/log.hpp"
#include "ops/metrics.hpp"
#include "ops/stats.hpp"
#include "ops/trace.hpp"
#include "storage/sqlite_repository.hpp"

namespace chess::ops {
namespace {

using namespace std::chrono_literals;

// Collects log lines.
struct Lines {
    std::mutex mutex;
    std::vector<std::string> lines;
    Logger::Sink sink() {
        return [this](std::string_view line) {
            std::lock_guard lock(mutex);
            lines.emplace_back(line);
        };
    }
    std::vector<nlohmann::json> json() {
        std::lock_guard lock(mutex);
        std::vector<nlohmann::json> out;
        for (const auto& l : lines) out.push_back(nlohmann::json::parse(l));
        return out;
    }
};

// --- Logs ----------------------------------------------------------------------

TEST(OpsLog, JsonEscaping) {
    std::string out;
    append_json_escaped(out, "a\"b\\c\nd\te\x01" "f");
    EXPECT_EQ(out, R"(a\"b\\c\nd\te\u0001f)");
    // Whatever goes in, the line parses as JSON and the text comes back.
    const std::string nasty = "quote\" backslash\\ newline\n control\x1f unicode \xc3\xa9";
    Lines lines;
    Logger logger(lines.sink());
    logger.info(nasty, {{"field", nasty}});
    const auto j = lines.json().at(0);
    EXPECT_EQ(j["msg"], nasty);
    EXPECT_EQ(j["field"], nasty);
}

TEST(OpsLog, StructuredLineHasTheStandardFieldsAndTypes) {
    Lines lines;
    Logger logger(lines.sink(), LogFormat::Json, Level::Info, "svc");
    logger.debug("hidden");  // below the level
    logger.warn("db slow", {{"op", "add_game"}, {"ms", 312.5}, {"rows", 3}, {"ok", false}});
    const auto all = lines.json();
    ASSERT_EQ(all.size(), 1u);
    const auto& j = all[0];
    EXPECT_EQ(j["level"], "warn");
    EXPECT_EQ(j["service"], "svc");
    EXPECT_EQ(j["msg"], "db slow");
    EXPECT_EQ(j["op"], "add_game");
    EXPECT_DOUBLE_EQ(j["ms"].get<double>(), 312.5);
    EXPECT_EQ(j["rows"], 3);
    EXPECT_EQ(j["ok"], false);
    EXPECT_TRUE(j.contains("ts"));
}

TEST(OpsLog, TraceContextIsAddedToEveryLineInScope) {
    Lines lines;
    Logger logger(lines.sink());
    {
        ScopedContext ctx({"4bf92f3577b34da6a3ce929d0e0e4736", "00f067aa0ba902b7"});
        logger.info("inside");
        {
            ScopedContext inner({"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "bbbbbbbbbbbbbbbb"});
            logger.info("nested");
        }
        logger.info("inside again");
    }
    logger.info("outside");
    const auto all = lines.json();
    ASSERT_EQ(all.size(), 4u);
    EXPECT_EQ(all[0]["trace_id"], "4bf92f3577b34da6a3ce929d0e0e4736");
    EXPECT_EQ(all[1]["trace_id"], "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    EXPECT_EQ(all[2]["trace_id"], "4bf92f3577b34da6a3ce929d0e0e4736");
    EXPECT_FALSE(all[3].contains("trace_id"));
}

TEST(OpsLog, Ids) {
    const auto id = random_id(16);
    EXPECT_EQ(id.size(), 32u);
    EXPECT_TRUE(is_hex_id(id, 32));
    EXPECT_NE(id, random_id(16));
    EXPECT_FALSE(is_hex_id("xyz", 3));
    EXPECT_FALSE(is_hex_id(std::string(32, '0'), 32));  // all zero: invalid in W3C trace context
}

// --- Metrics --------------------------------------------------------------------

void exercise_registry(MetricsRegistry& m) {
    m.counter("t_requests_total", "Requests.", {{"type", "move"}}).inc();
    m.counter("t_requests_total", "Requests.", {{"type", "move"}}).inc(2);
    m.counter("t_requests_total", "Requests.", {{"type", "ping"}}).inc();
    m.gauge("t_active", "Active.").set(5);
    m.gauge("t_active", "Active.").dec();
    auto& h = m.histogram("t_latency_seconds", "Latency.", {0.01, 0.1, 1});
    for (const double v : {0.005, 0.05, 0.05, 0.5, 5.0}) h.observe(v);
    EXPECT_EQ(h.count(), 5u);
    EXPECT_NEAR(h.sum(), 5.605, 1e-9);

    const std::string text = m.render();
    EXPECT_NE(text.find("# TYPE t_requests_total counter"), std::string::npos) << text;
    EXPECT_NE(text.find("# TYPE t_latency_seconds histogram"), std::string::npos) << text;
    EXPECT_EQ(find_sample(text, "t_requests_total", R"(type="move")"), 3);
    EXPECT_EQ(find_sample(text, "t_requests_total", R"(type="ping")"), 1);
    EXPECT_EQ(find_sample(text, "t_active"), 4);
    // Buckets are cumulative: le="0.1" counts everything <= 0.1.
    EXPECT_EQ(find_sample(text, "t_latency_seconds_bucket", R"(le="0.01")"), 1);
    EXPECT_EQ(find_sample(text, "t_latency_seconds_bucket", R"(le="0.1")"), 3);
    EXPECT_EQ(find_sample(text, "t_latency_seconds_bucket", R"(le="1")"), 4);
    EXPECT_EQ(find_sample(text, "t_latency_seconds_bucket", R"(le="+Inf")"), 5);
    EXPECT_EQ(find_sample(text, "t_latency_seconds_count"), 5);
    EXPECT_NEAR(*find_sample(text, "t_latency_seconds_sum"), 5.605, 1e-9);
}

TEST(OpsMetrics, BuiltinRegistryRendersPrometheusText) {
    auto m = MetricsRegistry::create_builtin();
    exercise_registry(*m);
}

TEST(OpsMetrics, DefaultBackendBehavesTheSame) {
    // prometheus-cpp where it was found (Windows/vcpkg), else the built-in one.
    std::cout << "[ backend  ] " << MetricsRegistry::backend() << "\n";
    auto m = MetricsRegistry::create();
    exercise_registry(*m);
}

TEST(OpsMetrics, BuiltinHistogramBoundaryGoesInTheBucket) {
    auto m = MetricsRegistry::create_builtin();
    m->histogram("b_seconds", "B.", {1, 2}).observe(1.0);  // le means <=
    EXPECT_EQ(find_sample(m->render(), "b_seconds_bucket", R"(le="1")"), 1);
}

TEST(OpsMetrics, ConcurrentUpdatesAreNotLost) {
    auto m = MetricsRegistry::create();
    auto& c = m->counter("c_total", "C.");
    auto& h = m->histogram("h_seconds", "H.", latency_buckets());
    std::vector<std::jthread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 10000; ++i) {
                c.inc();
                h.observe(0.001);
            }
        });
    }
    threads.clear();
    EXPECT_EQ(c.value(), 40000);
    EXPECT_EQ(h.count(), 40000u);
}

// --- Traces ---------------------------------------------------------------------

TEST(OpsTrace, ChildSpansShareTheTraceAndLinkToTheParent) {
    Lines lines;
    Logger logger(lines.sink());
    SpanSink sink(&logger);
    auto tracer = Tracer::create(sink);
    std::string trace, parent_span;
    {
        Span move = tracer->start("move", "4bf92f3577b34da6a3ce929d0e0e4736");
        trace = move.trace_id();
        parent_span = move.span_id();
        EXPECT_EQ(trace, "4bf92f3577b34da6a3ce929d0e0e4736");  // the caller's id is kept
        EXPECT_EQ(current_context().trace_id, trace);
        {
            Span db = tracer->start("db.add_game");
            db.set_attribute("rows", std::int64_t{1});
            db.set_error("disk full");
        }
        logger.info("in the move");
    }
    EXPECT_TRUE(current_context().trace_id.empty());
    const auto spans = sink.recent();
    ASSERT_EQ(spans.size(), 2u);
    EXPECT_EQ(spans[0].name, "db.add_game");  // the child ends first
    EXPECT_EQ(spans[0].trace_id, trace);
    EXPECT_EQ(spans[0].parent_id, parent_span);
    EXPECT_TRUE(spans[0].error);
    EXPECT_EQ(spans[1].name, "move");
    EXPECT_TRUE(is_hex_id(spans[1].span_id, 16));
    // The log line written inside the move carries its ids.
    bool found = false;
    for (const auto& j : lines.json()) {
        if (j["msg"] == "in the move") {
            found = true;
            EXPECT_EQ(j["trace_id"], trace);
        }
    }
    EXPECT_TRUE(found);
}

TEST(OpsTrace, NewTraceWithoutHintAndDisabledTracer) {
    SpanSink sink(nullptr);
    auto tracer = Tracer::create_builtin(sink);
    {
        Span s = tracer->start("x");
        EXPECT_TRUE(is_hex_id(s.trace_id(), 32));
    }
    tracer->set_enabled(false);
    {
        Span s = tracer->start("y");
        EXPECT_FALSE(s.active());
        s.set_attribute("k", "v");  // a no-op, not a crash
    }
    EXPECT_EQ(sink.total(), 1u);
}

// --- Configuration -----------------------------------------------------------------

std::vector<OptionSpec> test_schema() {
    return {
        {"port", OptionType::Int, "7878", "port", 0, 65535},
        {"bind", OptionType::String, "127.0.0.1", "address"},
        {"log_format", OptionType::String, "json", "format", 0, 0, {"json", "text"}},
        {"announce", OptionType::Bool, "false", "announce"},
        {"idle_timeout_s", OptionType::Int, "60", "idle", 1, 86400, {}, {"--idle-timeout"}},
        {"db", OptionType::String, "chess.db", "db"},
    };
}

EnvLookup fake_env(std::map<std::string, std::string> vars) {
    return [vars = std::move(vars)](const std::string& name) -> std::optional<std::string> {
        const auto it = vars.find(name);
        if (it == vars.end()) return std::nullopt;
        return it->second;
    };
}

struct TempFile {
    std::filesystem::path path;
    explicit TempFile(const std::string& content, const std::string& name = "ops_test") {
        path = std::filesystem::temp_directory_path() / (name + "_" + random_id(4) + ".json");
        write(content);
    }
    void write(const std::string& content) const { std::ofstream(path, std::ios::binary | std::ios::trunc) << content; }
    ~TempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

TEST(OpsConfig, DefaultsFileEnvCliInOrder) {
    TempFile file(R"({"port": 1000, "bind": "0.0.0.0", "log_format": "text"})");
    Config c(test_schema());
    auto ok = c.load({"--config", file.path.string(), "--port", "3000"},
                     fake_env({{"CHESSCPP_PORT", "2000"}, {"CHESSCPP_BIND", "10.0.0.1"}}));
    ASSERT_TRUE(ok) << ok.error();
    EXPECT_EQ(c.integer("port"), 3000);       // CLI beats env, file, default
    EXPECT_EQ(c.source("port"), "--port");
    EXPECT_EQ(c.str("bind"), "10.0.0.1");     // env beats file
    EXPECT_EQ(c.source("bind"), "env CHESSCPP_BIND");
    EXPECT_EQ(c.str("log_format"), "text");   // file beats default
    EXPECT_TRUE(c.source("log_format").starts_with("file "));
    EXPECT_EQ(c.integer("idle_timeout_s"), 60);  // default
    EXPECT_EQ(c.source("idle_timeout_s"), "default");
}

TEST(OpsConfig, CommandLineForms) {
    Config c(test_schema());
    auto ok = c.load({"--port=81", "--announce", "--idle-timeout", "5", "--log-format", "text"}, fake_env({}));
    ASSERT_TRUE(ok) << ok.error();
    EXPECT_EQ(c.integer("port"), 81);
    EXPECT_TRUE(c.boolean("announce"));
    EXPECT_EQ(c.integer("idle_timeout_s"), 5);  // an alias
    EXPECT_EQ(c.str("log_format"), "text");     // --log-format and --log_format both work
}

TEST(OpsConfig, EveryErrorIsReportedWithItsSource) {
    TempFile file(R"({"port": "eighty", "idle_timout_s": 5})");
    Config c(test_schema());
    auto ok = c.load({"--config", file.path.string(), "--log-format", "xml", "--bogus", "1"},
                     fake_env({{"CHESSCPP_ANNOUNCE", "maybe"}}));
    ASSERT_FALSE(ok);
    const std::string& e = ok.error();
    EXPECT_NE(e.find("port"), std::string::npos) << e;
    EXPECT_NE(e.find("did you mean \"idle_timeout_s\""), std::string::npos) << e;  // a typo in the file
    EXPECT_NE(e.find("xml"), std::string::npos) << e;
    EXPECT_NE(e.find("json, text"), std::string::npos) << e;  // the allowed values
    EXPECT_NE(e.find("env CHESSCPP_ANNOUNCE"), std::string::npos) << e;
    EXPECT_NE(e.find("--bogus"), std::string::npos) << e;
    EXPECT_GE(std::count(e.begin(), e.end(), '\n'), 4);  // one line per problem, all at once
}

TEST(OpsConfig, RangesAndTypes) {
    const OptionSpec port{"port", OptionType::Int, "0", "", 0, 65535};
    EXPECT_EQ(Config::parse_value(port, "8080"), "8080");
    EXPECT_FALSE(Config::parse_value(port, "65536"));
    EXPECT_FALSE(Config::parse_value(port, "80x"));
    EXPECT_FALSE(Config::parse_value(port, ""));
    EXPECT_FALSE(Config::parse_value(port, "-1"));
    const OptionSpec flag{"x", OptionType::Bool};
    EXPECT_EQ(Config::parse_value(flag, "yes"), "true");
    EXPECT_EQ(Config::parse_value(flag, "0"), "false");
    EXPECT_FALSE(Config::parse_value(flag, "maybe"));
}

TEST(OpsConfig, MissingOrBrokenFileIsAnError) {
    Config c(test_schema());
    EXPECT_FALSE(c.load({"--config", "/definitely/not/here.json"}, fake_env({})));
    TempFile broken("{ not json");
    Config d(test_schema());
    EXPECT_FALSE(d.load({"--config", broken.path.string()}, fake_env({})));
}

TEST(OpsConfig, FlagsFromEveryLayer) {
    TempFile file(R"({"flags": {"a": true, "b": 1}})");
    Config c(test_schema());
    auto ok = c.load({"--config", file.path.string(), "--flag", "b=3"}, fake_env({{"CHESSCPP_FLAGS", "b=2,c=x"}}));
    ASSERT_TRUE(ok) << ok.error();
    EXPECT_EQ(c.flags().at("a"), "true");
    EXPECT_EQ(c.flags().at("b"), "3");
    EXPECT_EQ(c.flags().at("c"), "x");
}

TEST(OpsConfig, DescribeHidesSecrets) {
    Config c(test_schema());
    ASSERT_TRUE(c.load({"--db", "postgresql://chess:hunter2@db:5432/chess"}, fake_env({})));
    const auto text = c.describe();
    EXPECT_EQ(text.find("hunter2"), std::string::npos) << text;
    EXPECT_NE(text.find("--db"), std::string::npos) << text;
}

TEST(OpsConfig, EditDistance) {
    EXPECT_EQ(edit_distance("port", "port"), 0u);
    EXPECT_EQ(edit_distance("idle_timout_s", "idle_timeout_s"), 1u);
    EXPECT_EQ(edit_distance("", "abc"), 3u);
    EXPECT_EQ(edit_distance("kitten", "sitting"), 3u);
}

// --- Feature flags ---------------------------------------------------------------

TEST(OpsFlags, TypedReadsWithFallbacks) {
    FeatureFlags f({{"on", "true"}, {"n", "250"}, {"s", "hello"}, {"bad", "x"}});
    EXPECT_TRUE(f.enabled("on"));
    EXPECT_FALSE(f.enabled("missing"));
    EXPECT_TRUE(f.enabled("missing", true));
    EXPECT_EQ(f.number("n"), 250);
    EXPECT_EQ(f.number("bad", 7), 7);
    EXPECT_EQ(f.text("s"), "hello");
    const auto g = f.generation();
    f.set("on", "false");
    EXPECT_FALSE(f.enabled("on"));
    EXPECT_GT(f.generation(), g);
}

TEST(OpsFlags, ParseJson) {
    auto m = FeatureFlags::parse_json(R"({"a": true, "b": 12, "c": "x"})");
    ASSERT_TRUE(m) << m.error();
    EXPECT_EQ(m->at("a"), "true");
    EXPECT_EQ(m->at("b"), "12");
    EXPECT_FALSE(FeatureFlags::parse_json("[1, 2]"));
    EXPECT_FALSE(FeatureFlags::parse_json(R"({"a": {"nested": 1}})"));
}

TEST(OpsFlags, FileOverridesConfigAndRemovingAKeyRestoresIt) {
    FeatureFlags f({{"a", "1"}, {"b", "1"}});
    f.replace({{"a", "2"}});
    EXPECT_EQ(f.number("a"), 2);
    f.replace({});
    EXPECT_EQ(f.number("a"), 1);  // back to the configuration's value
}

TEST(OpsFlags, WatcherReloadsAtRuntime) {
    TempFile file(R"({"fault.db_latency_ms": 0})", "flags");
    FeatureFlags flags;
    std::vector<std::string> events;
    std::mutex mutex;
    FlagsWatcher watcher(flags, file.path, 20ms, [&](std::string_view e) {
        std::lock_guard lock(mutex);
        events.emplace_back(e);
    });
    EXPECT_EQ(flags.number("fault.db_latency_ms", -1), 0);  // read at construction

    file.write(R"({"fault.db_latency_ms": 250, "protocol.v2": false})");
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (flags.number("fault.db_latency_ms") != 250 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(10ms);
    EXPECT_EQ(flags.number("fault.db_latency_ms"), 250);
    EXPECT_FALSE(flags.enabled("protocol.v2", true));

    // A broken file keeps the last good flags.
    file.write("{ oops");
    std::this_thread::sleep_for(150ms);
    EXPECT_EQ(flags.number("fault.db_latency_ms"), 250);
    std::lock_guard lock(mutex);
    EXPECT_FALSE(events.empty());
}

TEST(OpsFlags, PollReportsChanges) {
    TempFile file(R"({"x": 1})", "flags");
    FeatureFlags flags;
    FlagsWatcher watcher(flags, file.path, 1h);  // no background reloads during the test
    EXPECT_EQ(flags.number("x"), 1);
    EXPECT_EQ(watcher.poll(), false);  // unchanged
    file.write(R"({"x": 2})");
    EXPECT_EQ(watcher.poll(), true);
    EXPECT_EQ(flags.number("x"), 2);
    file.write("not json");
    EXPECT_FALSE(watcher.poll().has_value());  // an error...
    EXPECT_EQ(flags.number("x"), 2);           // ...and the old flags stay
}

// --- Health -------------------------------------------------------------------------

TEST(OpsHealth, ReadyNeedsEveryCriticalCheckFreshAndOk) {
    std::atomic<bool> db_ok{true};
    HealthMonitor h({{"db", [&]() -> std::expected<std::string, std::string> {
                          if (db_ok) return "12 games";
                          return std::unexpected("database is locked");
                      }},
                     {"cache", []() -> std::expected<std::string, std::string> { return std::unexpected("cold"); }, false}},
                    1h, 10s);
    EXPECT_FALSE(h.ready());  // never checked: not ready
    h.run_once();
    EXPECT_TRUE(h.ready());   // the non-critical failure doesn't count
    const auto report = nlohmann::json::parse(h.report_json());
    EXPECT_EQ(report["status"], "ready");
    EXPECT_EQ(report["checks"]["db"]["ok"], true);
    EXPECT_EQ(report["checks"]["cache"]["ok"], false);

    db_ok = false;
    h.run_once();
    EXPECT_FALSE(h.ready());
    EXPECT_EQ(nlohmann::json::parse(h.report_json())["checks"]["db"]["detail"], "database is locked");

    db_ok = true;
    h.run_once();
    EXPECT_TRUE(h.ready());
    // Stale results count as failures: a hung checker must not look healthy.
    EXPECT_FALSE(h.ready(std::chrono::steady_clock::now() + 11s));
    h.set_draining(true);
    EXPECT_FALSE(h.ready());
    EXPECT_EQ(nlohmann::json::parse(h.report_json())["status"], "draining");
}

TEST(OpsHealth, BackgroundChecksRun) {
    std::atomic<int> calls{0};
    HealthMonitor h({{"x", [&]() -> std::expected<std::string, std::string> {
                         ++calls;
                         return "ok";
                     }}},
                    10ms);
    h.start();
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (calls < 3 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(5ms);
    h.stop();
    EXPECT_GE(calls.load(), 3);
    EXPECT_TRUE(h.ready());
}

TEST(OpsHealth, AThrowingProbeIsAFailedCheck) {
    HealthMonitor h({{"x", []() -> std::expected<std::string, std::string> { throw std::runtime_error("boom"); }}}, 1h);
    h.run_once();
    EXPECT_FALSE(h.ready());
}

// --- SLO arithmetic -------------------------------------------------------------------

TEST(OpsStats, NearestRankPercentiles) {
    std::vector<double> v;
    for (int i = 1; i <= 100; ++i) v.push_back(i);
    EXPECT_EQ(percentile(v, 50), 50);
    EXPECT_EQ(percentile(v, 99), 99);
    EXPECT_EQ(percentile(v, 100), 100);
    EXPECT_EQ(percentile(v, 0), 1);
    EXPECT_EQ(percentile({}, 50), 0);
    EXPECT_EQ(percentile({7}, 99), 7);
    EXPECT_EQ(percentile({1, 2, 3}, 50), 2);
    EXPECT_EQ(percentile({1, 2, 3, 4}, 50), 2);
    EXPECT_EQ(percentile({1, 2, 3, 4}, 51), 3);
    const auto s = summarize({5, 1, 4, 2, 3});
    EXPECT_EQ(s.count, 5u);
    EXPECT_EQ(s.p50, 3);
    EXPECT_EQ(s.max, 5);
    EXPECT_DOUBLE_EQ(s.mean, 3);
}

TEST(OpsStats, ErrorBudget) {
    // 99.9% of 1,000,000 moves under the SLO: 1,000 may be slow.
    EXPECT_NEAR(error_budget_used(0.999, 1'000'000, 250), 0.25, 1e-9);
    EXPECT_NEAR(error_budget_used(0.999, 1'000'000, 1'000), 1.0, 1e-9);
    EXPECT_NEAR(burn_rate(0.999, 0.0144), 14.4, 1e-9);
    EXPECT_NEAR(burn_rate(0.999, 0.001), 1.0, 1e-9);
}

// --- The instrumented repository (metrics + drills on the database) ----------------------

storage::GameRecord sample_game() {
    storage::GameRecord g;
    g.white = "alice";
    g.black = "bob";
    g.result = "1-0";
    g.moves = {"e2e4"};
    return g;
}

TEST(OpsRepository, MeasuresEveryCall) {
    auto sqlite = storage::SqliteRepository::open(":memory:");
    ASSERT_TRUE(sqlite);
    auto metrics = MetricsRegistry::create_builtin();
    InstrumentedRepository repo(**sqlite, {metrics.get()});
    ASSERT_TRUE(repo.add_game(sample_game()));
    ASSERT_TRUE(repo.list_games(10, 0));
    ASSERT_TRUE(repo.list_games(10, 0));
    const auto text = metrics->render();
    EXPECT_EQ(find_sample(text, "chess_db_latency_seconds_count", R"(op="add_game")"), 1);
    EXPECT_EQ(find_sample(text, "chess_db_latency_seconds_count", R"(op="list_games")"), 2);
}

TEST(OpsRepository, SlowDbFaultDelaysCallsAndIsVisible) {
    auto sqlite = storage::SqliteRepository::open(":memory:");
    ASSERT_TRUE(sqlite);
    auto metrics = MetricsRegistry::create_builtin();
    Lines lines;
    Logger logger(lines.sink());
    FeatureFlags flags;
    InstrumentedRepository repo(**sqlite, {metrics.get(), nullptr, &logger, &flags, 50});

    auto t0 = std::chrono::steady_clock::now();
    ASSERT_TRUE(repo.stats());
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 50ms);

    flags.set("fault.db_latency_ms", "120");
    t0 = std::chrono::steady_clock::now();
    ASSERT_TRUE(repo.stats());
    EXPECT_GE(std::chrono::steady_clock::now() - t0, 120ms);
    const auto text = metrics->render();
    EXPECT_EQ(find_sample(text, "chess_faults_injected_total", R"(fault="db_latency")"), 1);
    bool logged = false;
    for (const auto& j : lines.json()) logged |= j["msg"] == "db slow" && j["op"] == "stats";
    EXPECT_TRUE(logged);
}

TEST(OpsRepository, ErrorFaultFailsCalls) {
    auto sqlite = storage::SqliteRepository::open(":memory:");
    ASSERT_TRUE(sqlite);
    auto metrics = MetricsRegistry::create_builtin();
    FeatureFlags flags(FeatureFlags::Map{{"fault.db_error_pct", "100"}});
    InstrumentedRepository repo(**sqlite, {metrics.get(), nullptr, nullptr, &flags});
    auto r = repo.add_game(sample_game());
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code, storage::ErrorCode::Unavailable);
    EXPECT_EQ(find_sample(metrics->render(), "chess_db_errors_total", R"(op="add_game")"), 1);
    flags.set("fault.db_error_pct", "0");
    EXPECT_TRUE(repo.add_game(sample_game()));
}

// --- The engine monitor ---------------------------------------------------------------------

// An engine that never answers (a hung process).
class HungEngine final : public IEngine {
public:
    void search_async(SearchRequest, SearchCallback done) override { pending_ = std::move(done); }
    void stop() override {}
    void cancel_pending() override { pending_ = nullptr; }

private:
    SearchCallback pending_;
};

TEST(OpsEngineMonitor, HealthyEngine) {
    auto metrics = MetricsRegistry::create_builtin();
    EngineMonitor m([]() -> std::expected<std::unique_ptr<IEngine>, std::string> { return std::make_unique<FakeEngine>(); }, {},
                    metrics.get());
    auto p = m.probe();
    ASSERT_TRUE(p) << p.error();
    EXPECT_TRUE(m.up());
    EXPECT_EQ(find_sample(metrics->render(), "chess_engine_up"), 1);
    auto a = m.analyze("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 10ms);
    ASSERT_TRUE(a) << a.error();
    EXPECT_FALSE(a->bestmove.empty());
    EXPECT_FALSE(m.analyze("not a fen", 10ms));
}

TEST(OpsEngineMonitor, HungEngineIsRestartedWithBackoff) {
    int starts = 0;
    EngineMonitor::Options o;
    o.probe_timeout = 30ms;
    o.backoff_initial = 20ms;
    o.backoff_max = 40ms;
    EngineMonitor m(
        [&]() -> std::expected<std::unique_ptr<IEngine>, std::string> {
            ++starts;
            if (starts == 1) return std::make_unique<HungEngine>();
            return std::make_unique<FakeEngine>();
        },
        o);
    EXPECT_FALSE(m.probe());  // hung: thrown away
    EXPECT_FALSE(m.up());
    EXPECT_FALSE(m.probe());  // within the backoff: no restart yet
    EXPECT_EQ(starts, 1);
    std::this_thread::sleep_for(30ms);
    EXPECT_TRUE(m.probe());   // restarted
    EXPECT_EQ(m.restarts(), 1);
}

TEST(OpsEngineMonitor, CrashLoopFaultFailsEveryProbe) {
    auto metrics = MetricsRegistry::create_builtin();
    FeatureFlags flags(FeatureFlags::Map{{"fault.engine_crash_loop", "true"}});
    EngineMonitor::Options o;
    o.backoff_initial = 1ms;
    o.backoff_max = 2ms;
    EngineMonitor m([]() -> std::expected<std::unique_ptr<IEngine>, std::string> { return std::make_unique<FakeEngine>(); }, o,
                    metrics.get(), nullptr, &flags);
    for (int i = 0; i < 5; ++i) {
        EXPECT_FALSE(m.probe());
        std::this_thread::sleep_for(5ms);
    }
    EXPECT_GE(m.restarts(), 3);
    const auto text = metrics->render();
    EXPECT_EQ(find_sample(text, "chess_engine_up"), 0);
    EXPECT_GE(*find_sample(text, "chess_engine_restarts_total"), 3);
    // The fault off: still a crash loop until the restarts leave the window
    // (more than crash_loop_restarts in crash_loop_window).
    flags.set("fault.engine_crash_loop", "false");
    auto p = m.probe();
    ASSERT_FALSE(p);
    EXPECT_NE(p.error().find("crash loop"), std::string::npos) << p.error();
}

TEST(OpsEngineMonitor, RealStockfishIfAvailable) {
    const char* exe = std::getenv("CHESSCPP_STOCKFISH");
    if (!exe || !std::filesystem::exists(exe)) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run against a real engine";
    EngineMonitor m(
        [exe]() -> std::expected<std::unique_ptr<IEngine>, std::string> {
            UciEngine::Options o;
            o.exe = exe;
            auto e = UciEngine::start(o);
            if (!e) return std::unexpected(e.error());
            return std::unique_ptr<IEngine>(std::move(*e));
        },
        {});
    auto p = m.probe();
    ASSERT_TRUE(p) << p.error();
    EXPECT_NE(p->find("bestmove"), std::string::npos);
}

}  // namespace
}  // namespace chess::ops

// chess_server: online play, REST game history and WebSocket spectating.
//
// Configuration (track 12): defaults < JSON file < environment < command line.
//   chess_server [--config FILE] [--key value | --key=value]... [--flag NAME=VALUE]...
//   chess_server --help          every option, its default and its environment variable
//
//   --bind ADDR          listen address (default 127.0.0.1; 0.0.0.0 for other machines)
//   --port N             binary protocol + HTTP + WebSocket (default 7878; 0 = any)
//   --db FILE|URL        SQLite file (default chess_server.db; ":memory:" for none on disk),
//                        or postgresql://user:pass@host/db (if built with libpqxx)
//   --tls-cert FILE      PEM certificate chain  } both: also listen with TLS
//   --tls-key FILE       PEM private key        }  (or $CHESS_SERVER_TLS_KEY / $CHESS_SERVER_TLS_KEY_FILE;
//                                                  the file must be private: mode 0600 on Linux)
//   --tls-port N         TLS port (default 7879)
//   --announce           announce on the LAN (UDP multicast 239.255.43.21:47321)
//   --threads N          I/O threads (default 1)
//   --idle-timeout S     close silent connections after S seconds (default 60)
//   --log-format F       json (default) or text;  --log-level L: debug, info, warn, error
//   --flags-file FILE    feature flags (JSON), re-read when it changes (docs/ops/flags.md)
//   --engine EXE         a UCI engine: monitored, part of /api/ready
//   --drain-timeout-s S  on SIGTERM/Ctrl-C: let games finish for up to S seconds (default 20)
//   --unready-grace-ms M on SIGTERM: answer /api/ready with 503 for M ms before closing the port
//   --quiet              warnings and errors only
// Every option also comes from the environment: CHESSCPP_PORT=7878, CHESSCPP_DB=...
//
// Operations: GET /metrics (Prometheus), /api/live, /api/ready, /api/version,
// /api/flags, /api/traces. Stop it with SIGTERM or Ctrl-C (graceful: see
// ChessServer::drain); a second signal exits at once.
//
//   chess_client register alice secret && chess_client play alice secret
//   curl http://127.0.0.1:7878/api/games
//   a browser on http://127.0.0.1:7878/

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

#include "chesscpp/version.hpp"
#include "engine/uci_engine.hpp"
#include "net/auth.hpp"
#include "net/discovery.hpp"
#include "net/server.hpp"
#include "ops/config.hpp"
#include "ops/engine_monitor.hpp"
#include "ops/flags.hpp"
#include "ops/health.hpp"
#include "ops/instrumented_repository.hpp"
#include "ops/log.hpp"
#include "ops/metrics.hpp"
#include "ops/trace.hpp"
#include "security/crash_handler.hpp"
#include "security/secrets.hpp"
#include "storage/pg_repository.hpp"
#include "storage/sqlite_repository.hpp"

namespace {

std::atomic<bool> stop_requested{false};
extern "C" void on_signal(int) {
    // The first signal drains; a second one (an impatient operator, or the
    // orchestrator's grace period running out) exits at once.
    if (stop_requested.exchange(true)) std::_Exit(130);
}

std::optional<std::string> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

std::vector<chess::ops::OptionSpec> schema() {
    using chess::ops::OptionType;
    return {
        {"bind", OptionType::String, "127.0.0.1", "listen address (0.0.0.0: every interface)"},
        {"port", OptionType::Int, "7878", "binary protocol + HTTP + WebSocket port (0: any)", 0, 65535},
        {"tls_port", OptionType::Int, "7879", "TLS port (with --tls-cert and --tls-key)", 0, 65535},
        {"tls_cert", OptionType::String, "", "PEM certificate chain"},
        {"tls_key", OptionType::String, "", "PEM private key file (a secret: mode 0600)"},
        {"db", OptionType::String, "chess_server.db", "SQLite file, :memory:, or postgresql:// URL"},
        {"name", OptionType::String, "chess_server", "server name (Welcome, discovery, logs)"},
        {"threads", OptionType::Int, "1", "I/O threads", 1, 256},
        {"idle_timeout_s", OptionType::Int, "60", "close silent connections after this many seconds", 1, 86400, {}, {"--idle-timeout"}},
        {"rate_per_second", OptionType::Int, "50", "requests per second per connection (token bucket)", 1, 1'000'000},
        {"pbkdf2_iterations", OptionType::Int, "200000", "password hashing cost (lower only for load tests)", 1, 10'000'000},
        {"announce", OptionType::Bool, "false", "announce on the LAN (UDP multicast)"},
        {"log_format", OptionType::String, "json", "log line format", 0, 0, {"json", "text"}},
        {"log_level", OptionType::String, "info", "lowest level logged", 0, 0, {"debug", "info", "warn", "error"}},
        {"quiet", OptionType::Bool, "false", "log warnings and errors only"},
        {"flags_file", OptionType::String, "", "feature flags file (JSON), re-read when it changes"},
        {"flags_poll_ms", OptionType::Int, "1000", "how often to check the flags file", 50, 600'000},
        {"engine", OptionType::String, "", "UCI engine executable: monitored and part of readiness"},
        {"health_interval_ms", OptionType::Int, "2000", "how often the readiness checks run", 50, 600'000},
        {"drain_timeout_s", OptionType::Int, "20", "graceful shutdown: how long games may continue", 0, 3600},
        {"unready_grace_ms", OptionType::Int, "0", "graceful shutdown: report unready this long before closing the port", 0, 600'000},
    };
}

}  // namespace

int main(int argc, char** argv) {
    using namespace chess;
    security::install_crash_handler_from_env(version::full);  // opt-in: CHESSCPP_CRASH_DIR

    ops::Config config(schema());
    if (auto loaded = config.load(std::vector<std::string>(argv + 1, argv + argc), ops::process_env()); !loaded) {
        std::cerr << loaded.error() << "\nchess_server --help lists the options.\n";
        return 2;
    }
    if (config.help_requested()) {
        std::cout << "usage: chess_server [--config FILE] [--key value]... [--flag NAME=VALUE]...\n\n" << config.usage();
        return 0;
    }

    // --- logs, metrics, traces, flags ------------------------------------------
    ops::Level level = ops::Level::Info;
    ops::parse_level(config.str("log_level"), level);
    if (config.boolean("quiet")) level = std::max(level, ops::Level::Warn);
    ops::Logger logger(ops::Logger::stderr_sink(), config.str("log_format") == "text" ? ops::LogFormat::Text : ops::LogFormat::Json,
                       level, config.str("name"));
    auto metrics = ops::MetricsRegistry::create();
    ops::SpanSink spans(logger.enabled(ops::Level::Debug) ? &logger : nullptr);  // span lines at debug only
    auto tracer = ops::Tracer::create(spans, config.str("name"));
    ops::FeatureFlags flags(ops::FeatureFlags::Map(config.flags().begin(), config.flags().end()));
    std::unique_ptr<ops::FlagsWatcher> watcher;
    if (const auto& file = config.str("flags_file"); !file.empty()) {
        watcher = std::make_unique<ops::FlagsWatcher>(flags, file, std::chrono::milliseconds(config.integer("flags_poll_ms")),
                                                      [&logger](std::string_view event) { logger.info("flags", {{"event", event}}); });
    }
    logger.info("starting", {{"version", version::full},
                             {"metrics", ops::MetricsRegistry::backend()},
                             {"tracing", ops::Tracer::backend()},
                             {"config", config.describe()}});

    // --- the database ------------------------------------------------------------
    const std::string& db = config.str("db");
    std::unique_ptr<storage::GameRepository> repo;
    if (db.starts_with("postgresql://") || db.starts_with("postgres://")) {
        auto pg = storage::open_postgres_repository(db);
        if (!pg) {
            logger.error("can't open the database", {{"db", "postgresql"}, {"error", pg.error().what()}});
            return 1;
        }
        repo = std::move(*pg);
    } else {
        auto sqlite = storage::SqliteRepository::open(db);
        if (!sqlite) {
            logger.error("can't open the database", {{"db", db}, {"error", sqlite.error().what()}});
            return 1;
        }
        repo = std::move(*sqlite);
    }
    // Metrics, spans and the drill faults around every database call.
    ops::InstrumentedRepository instrumented(*repo, {metrics.get(), tracer.get(), &logger, &flags});

    net::GameService::Options service_options;
    service_options.pbkdf2_iterations = static_cast<int>(config.integer("pbkdf2_iterations"));
    service_options.event_name = config.str("name");
    net::GameService service(service_options, &instrumented);

    // --- the engine and the readiness checks ---------------------------------------
    std::unique_ptr<ops::EngineMonitor> engine;
    std::vector<ops::HealthCheck> checks;
    checks.push_back({"db", [&service] { return service.check_database(); }, true});
    if (const auto& exe = config.str("engine"); !exe.empty()) {
        engine = std::make_unique<ops::EngineMonitor>(
            [exe]() -> std::expected<std::unique_ptr<IEngine>, std::string> {
                UciEngine::Options o;
                o.exe = exe;
                auto e = UciEngine::start(o);
                if (!e) return std::unexpected(e.error());
                return std::unique_ptr<IEngine>(std::move(*e));
            },
            ops::EngineMonitor::Options{}, metrics.get(), &logger, &flags);
        checks.push_back({"engine", [&engine] { return engine->probe(); }, true});
    }
    ops::HealthMonitor health(std::move(checks), std::chrono::milliseconds(config.integer("health_interval_ms")));
    health.start();

    // --- the server -------------------------------------------------------------
    net::ServerOptions options;
    options.bind_address = config.str("bind");
    options.port = static_cast<std::uint16_t>(config.integer("port"));
    options.tls_port = static_cast<std::uint16_t>(config.integer("tls_port"));
    options.name = config.str("name");
    options.threads = static_cast<int>(config.integer("threads"));
    options.idle_timeout = std::chrono::seconds(config.integer("idle_timeout_s"));
    options.rate_per_second = static_cast<double>(config.integer("rate_per_second"));
    options.rate_burst = std::max(100.0, 2 * options.rate_per_second);
    options.version = version::full;
    options.metrics = metrics.get();
    options.logger = &logger;
    options.tracer = tracer.get();
    options.spans = &spans;
    options.flags = &flags;
    options.health = &health;
    options.log = [&logger](std::string_view line) { logger.info(line); };

    const std::string& cert_file = config.str("tls_cert");
    const std::string& key_file = config.str("tls_key");
    if (!cert_file.empty() || !key_file.empty()) {
        // Track 11: the private key is a secret. It never comes from the
        // repository: from a private file (--tls-key, checked like any secret
        // file), or from $CHESS_SERVER_TLS_KEY(_FILE) as containers pass it.
        auto cert = read_file(cert_file);
        auto key = key_file.empty() ? security::load_secret("CHESS_SERVER_TLS_KEY") : security::read_secret_file(key_file);
        if (!cert) {
            logger.error("can't read the TLS certificate", {{"file", cert_file}});
            return 1;
        }
        if (!key) {
            logger.error("TLS private key", {{"error", key.error()}});
            return 1;
        }
        options.tls = net::TlsServerConfig{*cert, std::string(key->reveal())};
    }

    net::ChessServer server(options, service);
    if (auto started = server.start(); !started) {
        logger.error("can't start", {{"error", started.error()}});
        return 1;
    }

    std::unique_ptr<net::DiscoveryAnnouncer> announcer;
    if (config.boolean("announce")) {
        net::AnnouncerOptions a;
        a.announcement = {net::random_hex(8), 0, server.port(), false, options.name};
        announcer = net::DiscoveryAnnouncer::start(a);
        if (!announcer) logger.warn("can't start the LAN announcer");
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    while (!stop_requested) std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // Graceful shutdown: unready first, then drain, then stop.
    logger.info("shutdown requested");
    announcer.reset();
    const auto report = server.drain(std::chrono::seconds(config.integer("drain_timeout_s")),
                                     std::chrono::milliseconds(config.integer("unready_grace_ms")));
    server.stop();
    health.stop();
    watcher.reset();
    const auto s = server.stats();
    logger.info("bye", {{"connections", s.accepted},
                        {"frames", s.frames},
                        {"bad_frames", s.bad_frames},
                        {"rate_limited", s.rate_limited},
                        {"games_aborted", report.aborted},
                        {"events_flushed", report.events_flushed}});
    return 0;
}

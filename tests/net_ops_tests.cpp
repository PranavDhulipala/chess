// Track 12, part 2: chess_server in production: metrics, readiness, tracing
// through a request, graceful shutdown, and the drill faults.

#include "net_test_support.hpp"

#include <future>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>

#include "ops/instrumented_repository.hpp"
#include "ops/metrics.hpp"

namespace chess::net::test {
namespace {

const std::vector<std::pair<char, std::string>> FoolsMate{{'w', "f2f3"}, {'b', "e7e5"}, {'w', "g2g4"}, {'b', "d8h4"}};

void play(ChessClient& white, ChessClient& black, GameNo game, const std::vector<std::pair<char, std::string>>& moves) {
    for (const auto& [side, uci] : moves) {
        ChessClient& mover = side == 'w' ? white : black;
        auto ok = mover.move(game, uci);
        ASSERT_TRUE(ok) << uci << ": " << ok.error().message;
        ASSERT_TRUE(white.wait_for<MovePlayed>(5s));
        ASSERT_TRUE(black.wait_for<MovePlayed>(5s));
    }
}

struct Lines {
    std::mutex mutex;
    std::vector<std::string> lines;
    ops::Logger::Sink sink() {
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

// A server wired like apps/chess_server.cpp: everything instrumented.
struct OpsServer {
    explicit OpsServer(ServerOptions options = {}) {
        auto r = storage::SqliteRepository::open(":memory:");
        if (!r) throw std::runtime_error(r.error().what());
        sqlite = std::move(*r);
        metrics = ops::MetricsRegistry::create();
        tracer = ops::Tracer::create(spans);
        repo = std::make_unique<ops::InstrumentedRepository>(
            *sqlite, ops::RepositoryInstruments{metrics.get(), tracer.get(), &logger, &flags, 1'000});
        service = std::make_unique<GameService>(TestServer::test_service_options(), repo.get());
        health = std::make_unique<ops::HealthMonitor>(
            std::vector<ops::HealthCheck>{{"db", [this] { return service->check_database(); }, true}}, 1h);
        health->run_once();
        options.bind_address = "127.0.0.1";
        options.port = 0;
        options.version = "test-1.2.3";
        options.metrics = metrics.get();
        options.logger = &logger;
        options.tracer = tracer.get();
        options.spans = &spans;
        options.flags = &flags;
        options.health = health.get();
        server = std::make_unique<ChessServer>(std::move(options), *service);
        if (auto started = server->start(); !started) throw std::runtime_error(started.error());
    }

    std::string port() const { return std::to_string(server->port()); }
    std::unique_ptr<ChessClient> login(const std::string& user) const {
        ClientOptions o;
        o.host = "127.0.0.1";
        o.port = port();
        o.backoff = BackoffOptions{std::chrono::milliseconds(20), std::chrono::milliseconds(200), 2.0, 0.5};
        auto c = ChessClient::connect(std::move(o));
        if (!c) throw std::runtime_error("connect: " + c.error().message);
        (void)(*c)->register_user(user, "password-" + user);
        if (auto ok = (*c)->login(user, "password-" + user); !ok) throw std::runtime_error("login: " + ok.error().message);
        return std::move(*c);
    }
    std::string metrics_text() const {
        auto r = http_get("127.0.0.1", port(), "/metrics");
        if (!r) throw std::runtime_error(r.error().message);
        return r->body;
    }

    Lines lines;
    ops::Logger logger{lines.sink(), ops::LogFormat::Json, ops::Level::Debug};
    ops::SpanSink spans{&logger};
    ops::FeatureFlags flags;
    std::unique_ptr<ops::MetricsRegistry> metrics;
    std::unique_ptr<ops::Tracer> tracer;
    std::unique_ptr<storage::SqliteRepository> sqlite;
    std::unique_ptr<ops::InstrumentedRepository> repo;
    std::unique_ptr<GameService> service;
    std::unique_ptr<ops::HealthMonitor> health;
    std::unique_ptr<ChessServer> server;
};

TEST(NetOps, MetricsEndpointCountsAGame) {
    OpsServer s;
    auto alice = s.login("alice");
    auto bob = s.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    EXPECT_FALSE(alice->move(game, "e7e5"));  // not alice's piece: an error reply
    play(*alice, *bob, game, FoolsMate);
    ASSERT_TRUE(alice->wait_for<GameOver>(5s));

    auto r = http_get("127.0.0.1", s.port(), "/metrics");
    ASSERT_TRUE(r);
    EXPECT_EQ(r->status, 200);
    const std::string& text = r->body;
    EXPECT_EQ(ops::find_sample(text, "chess_moves_total"), 4);
    EXPECT_EQ(ops::find_sample(text, "chess_move_latency_seconds_count"), 5);  // the refused one too
    EXPECT_EQ(ops::find_sample(text, "chess_requests_total", R"(type="move")"), 5);
    EXPECT_EQ(ops::find_sample(text, "chess_games_finished_total"), 1);
    EXPECT_EQ(ops::find_sample(text, "chess_games_active"), 0);
    EXPECT_GE(*ops::find_sample(text, "chess_connections_active"), 2);
    EXPECT_GE(*ops::find_sample(text, "chess_connections_accepted_total"), 2);
    EXPECT_EQ(ops::find_sample(text, "chess_errors_total", R"(code="not_your_turn")").value_or(0) +
                  ops::find_sample(text, "chess_errors_total", R"(code="illegal_move")").value_or(0),
              1);
    EXPECT_EQ(ops::find_sample(text, "chess_build_info", R"(version="test-1.2.3")"), 1);
    EXPECT_EQ(ops::find_sample(text, "chess_db_latency_seconds_count", R"(op="add_game")"), 1);
    EXPECT_EQ(ops::find_sample(text, "chess_ready"), 1);
}

TEST(NetOps, ServerWithoutARegistryStillServesMetrics) {
    TestServer ts;
    auto r = http_get("127.0.0.1", ts.port(), "/metrics");
    ASSERT_TRUE(r);
    EXPECT_EQ(r->status, 200);
    EXPECT_NE(r->body.find("chess_connections_accepted_total"), std::string::npos);
}

TEST(NetOps, ReadinessFollowsTheChecks) {
    OpsServer s;
    auto r = http_get("127.0.0.1", s.port(), "/api/ready");
    ASSERT_TRUE(r);
    EXPECT_EQ(r->status, 200) << r->body;
    const auto j = nlohmann::json::parse(r->body);
    EXPECT_EQ(j["status"], "ready");
    EXPECT_EQ(j["checks"]["db"]["ok"], true);

    // The database check runs through the instrumented repository: the
    // injected fault makes it fail, and readiness follows.
    s.flags.set("fault.db_error_pct", "100");
    s.health->run_once();
    auto down = http_get("127.0.0.1", s.port(), "/api/ready");
    ASSERT_TRUE(down);
    EXPECT_EQ(down->status, 503);
    EXPECT_EQ(nlohmann::json::parse(down->body)["checks"]["db"]["ok"], false);
    // Liveness is not readiness: the process still answers.
    auto live = http_get("127.0.0.1", s.port(), "/api/live");
    ASSERT_TRUE(live);
    EXPECT_EQ(live->status, 200);
}

TEST(NetOps, VersionAndFlagsEndpoints) {
    OpsServer s;
    s.flags.set("fault.db_latency_ms", "0");
    auto v = http_get("127.0.0.1", s.port(), "/api/version");
    ASSERT_TRUE(v);
    const auto j = nlohmann::json::parse(v->body);
    EXPECT_EQ(j["version"], "test-1.2.3");
    EXPECT_EQ(j["protocol"]["max"], ProtocolVersion);
    auto f = http_get("127.0.0.1", s.port(), "/api/flags");
    ASSERT_TRUE(f);
    EXPECT_TRUE(nlohmann::json::parse(f->body).contains("fault.db_latency_ms"));
}

TEST(NetOps, TheClientsTraceIdReachesSpansAndLogs) {
    OpsServer s;
    auto alice = s.login("alice");
    auto bob = s.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    play(*alice, *bob, game, {FoolsMate.begin(), FoolsMate.end() - 1});
    const std::string trace = "4bf92f3577b34da6a3ce929d0e0e4736";
    ASSERT_TRUE(bob->move(game, "d8h4", {}, trace));  // the mating move: the game is stored
    ASSERT_TRUE(bob->wait_for<GameOver>(5s));

    // The server's "move" span has the client's trace id; the database span
    // inside it (storing the finished game) is its child.
    std::optional<ops::SpanRecord> move, db;
    for (const auto& sp : s.spans.recent()) {
        if (sp.trace_id != trace) continue;
        if (sp.name == "move") move = sp;
        if (sp.name == "db.add_game") db = sp;
    }
    ASSERT_TRUE(move);
    ASSERT_TRUE(db);
    EXPECT_EQ(db->parent_id, move->span_id);
    // And the log lines written while handling it carry the id too.
    int tagged = 0;
    for (const auto& j : s.lines.json()) {
        if (j.value("trace_id", "") == trace) ++tagged;
    }
    EXPECT_GE(tagged, 3);  // the move line and both span lines at least

    // GET /api/traces shows them.
    auto t = http_get("127.0.0.1", s.port(), "/api/traces");
    ASSERT_TRUE(t);
    EXPECT_NE(t->body.find(trace), std::string::npos);
}

TEST(NetOps, HttpTraceparentHeaderIsUsed) {
    OpsServer s;
    RawConnection raw(s.server->port());
    ASSERT_FALSE(raw.send_bytes("GET /api/games HTTP/1.1\r\nHost: x\r\nConnection: close\r\n"
                                "traceparent: 00-0af7651916cd43dd8448eb211c80319c-b7ad6b7169203331-01\r\n\r\n"));
    EXPECT_TRUE(raw.wait_closed());
    bool found = false;
    for (const auto& sp : s.spans.recent()) found |= sp.name == "db.list_games" && sp.trace_id == "0af7651916cd43dd8448eb211c80319c";
    EXPECT_TRUE(found);
}

TEST(NetOps, DrainLetsGamesFinishAndRefusesNewOnes) {
    OpsServer s;
    auto alice = s.login("alice");
    auto bob = s.login("bob");
    auto carol = s.login("carol");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");

    auto drained = std::async(std::launch::async, [&] { return s.server->drain(10s, 1s); });
    // While draining: not ready (the balancer stops routing here), no new games...
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!s.server->draining() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(5ms);
    auto ready = http_get("127.0.0.1", s.port(), "/api/ready");
    ASSERT_TRUE(ready);
    EXPECT_EQ(ready->status, 503);
    EXPECT_EQ(nlohmann::json::parse(ready->body)["status"], "draining");
    auto refused = carol->challenge("");
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code, ErrorCode::ShuttingDown);
    // ...but the game in progress goes on to its end.
    play(*alice, *bob, game, FoolsMate);
    auto over = alice->wait_for<GameOver>(5s);
    ASSERT_TRUE(over);
    EXPECT_EQ(over->result, "0-1");

    const DrainReport report = drained.get();
    EXPECT_EQ(report.live_at_start, 1);
    EXPECT_EQ(report.finished, 1);
    EXPECT_EQ(report.aborted, 0);
    EXPECT_FALSE(report.deadline_hit);
    s.server->stop();
}

TEST(NetOps, DrainDeadlineAbortsAndStoresGamesAndFlushesTheOutbox) {
    ServerOptions o;
    o.outbox_interval = std::chrono::hours(1);  // only the drain publishes
    std::mutex mutex;
    std::vector<std::string> published;
    o.on_game_saved = [&](const storage::OutboxEvent& e) {
        std::lock_guard lock(mutex);
        published.push_back(e.payload);
        return true;
    };
    OpsServer s(o);
    auto alice = s.login("alice");
    auto bob = s.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    play(*alice, *bob, game, {{'w', "e2e4"}});

    const DrainReport report = s.server->drain(200ms);
    EXPECT_EQ(report.live_at_start, 1);
    EXPECT_EQ(report.aborted, 1);
    EXPECT_TRUE(report.deadline_hit);
    EXPECT_EQ(report.events_flushed, 1);
    {
        std::lock_guard lock(mutex);
        EXPECT_EQ(published.size(), 1u);
    }
    // The players were told before the connection closed...
    auto over = alice->wait_for<GameOver>(5s);
    ASSERT_TRUE(over);
    EXPECT_EQ(over->result, "*");
    EXPECT_NE(over->reason.find("shutdown"), std::string::npos);
    EXPECT_NE(over->archive_id, 0);
    // ...and the unfinished game is in the database, not lost.
    auto stored = s.sqlite->get_game(over->archive_id);
    ASSERT_TRUE(stored && *stored);
    EXPECT_EQ((*stored)->result, "*");
    EXPECT_EQ((*stored)->moves.size(), 1u);
    s.server->stop();
}

TEST(NetOps, DroppedConnectionFaultIsSurvivedByTheClient) {
    OpsServer s;
    auto alice = s.login("alice");
    s.flags.set("fault.drop_connection_pct", "100");
    auto lost = alice->ping(7);
    EXPECT_FALSE(lost);  // dropped mid-request
    s.flags.set("fault.drop_connection_pct", "0");
    ASSERT_TRUE(alice->wait_connected(5s));
    EXPECT_TRUE(alice->ping(8));  // reconnected and resumed
    EXPECT_GE(alice->reconnects(), 1);
    EXPECT_GE(ops::find_sample(s.metrics_text(), "chess_faults_injected_total", R"(fault="drop_connection")").value_or(0), 1);
}

TEST(NetOps, ShuttingDownIsAnErrorCodeOldClientsCanRead) {
    EXPECT_EQ(to_string(ErrorCode::ShuttingDown), "shutting_down");
    auto e = decode_binary(encode_binary(Envelope{1, make_error(ErrorCode::ShuttingDown, "bye")}, 1), 1);
    ASSERT_TRUE(e);
    EXPECT_EQ(std::get<Error>(e->body).error_code(), ErrorCode::ShuttingDown);
}

}  // namespace
}  // namespace chess::net::test

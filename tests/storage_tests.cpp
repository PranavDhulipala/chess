// Track 12: persistence. The SQLite wrapper, migrations, the repository
// contract (run against SQLite, and PostgreSQL when CHESSCPP_PG_URL is set),
// the LRU cache, the connection pool, the outbox and JSON import/export.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <iostream>
#include <memory>
#include <regex>
#include <string>
#include <thread>
#include <vector>

#include <chesscpp/version.hpp>

#include "storage/analysis_cache.hpp"
#include "storage/connection_pool.hpp"
#include "storage/lru_cache.hpp"
#include "storage/migrations.hpp"
#include "storage/outbox.hpp"
#include "storage/pg_repository.hpp"
#include "storage/sqlite.hpp"
#include "storage/sqlite_repository.hpp"
#ifdef CHESSCPP_HAS_JSON
#include "storage/json_io.hpp"
#endif

namespace {

using namespace chess::storage;
using namespace std::chrono_literals;

// A database file in the temp directory, deleted (with its WAL files) at the end.
class TempDbFile {
public:
    TempDbFile() {
        static std::atomic<int> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = (std::filesystem::temp_directory_path() / std::format("chesscpp_test_{}_{}.db", stamp, counter++)).string();
    }
    ~TempDbFile() {
        std::error_code ec;
        for (const char* suffix : {"", "-wal", "-shm", "-journal"}) std::filesystem::remove(path_ + suffix, ec);
    }
    const std::string& path() const { return path_; }

private:
    std::string path_;
};

Database memory_db() {
    auto db = Database::open(":memory:");
    EXPECT_TRUE(db.has_value()) << (db ? "" : db.error().what());
    return std::move(*db);
}

GameRecord game_of(std::vector<std::string> moves, std::string result = "*") {
    GameRecord g;
    g.white = "Alice";
    g.black = "Bob";
    g.result = std::move(result);
    g.moves = std::move(moves);
    return g;
}

// ---------------------------------------------------------------------------
// The SQLite wrapper
// ---------------------------------------------------------------------------

TEST(SqliteWrapper, BindsAndReadsTypedValues) {
    auto db = memory_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (i INTEGER, r REAL, s TEXT, n INTEGER)"));
    auto insert = db.prepare("INSERT INTO t VALUES (?, ?, ?, ?)");
    ASSERT_TRUE(insert);
    const std::optional<int> none;
    ASSERT_TRUE(insert->bind_all(42, 2.5, std::string("hello"), none));
    ASSERT_TRUE(insert->run());
    ASSERT_TRUE(insert->bind_all(std::int64_t{1} << 40, 0.0, "c string", std::optional<int>(7)));
    ASSERT_TRUE(insert->run());

    auto select = db.prepare("SELECT i, r, s, n FROM t ORDER BY i");
    ASSERT_TRUE(select);
    auto row = select->step();
    ASSERT_TRUE(row && *row);
    EXPECT_EQ(select->column_int(0), 42);
    EXPECT_DOUBLE_EQ(select->column_double(1), 2.5);
    EXPECT_EQ(select->column_text(2), "hello");
    EXPECT_TRUE(select->column_is_null(3));
    EXPECT_EQ(select->column_optional_int(3), std::nullopt);
    row = select->step();
    ASSERT_TRUE(row && *row);
    EXPECT_EQ(select->column_int(0), std::int64_t{1} << 40);
    EXPECT_EQ(select->column_text(2), "c string");
    EXPECT_EQ(select->column_optional_int(3), 7);
    row = select->step();
    ASSERT_TRUE(row);
    EXPECT_FALSE(*row);  // done
}

TEST(SqliteWrapper, TextWithEmbeddedQuotesIsNotInjected) {
    auto db = memory_db();
    ASSERT_TRUE(db.exec("CREATE TABLE names (name TEXT)"));
    auto insert = db.prepare("INSERT INTO names VALUES (?)");
    ASSERT_TRUE(insert);
    const std::string evil = "x'); DROP TABLE names; --";
    ASSERT_TRUE(insert->bind_all(evil));
    ASSERT_TRUE(insert->run());
    EXPECT_EQ(db.query_int("SELECT count(*) FROM names").value(), 1);
}

TEST(SqliteWrapper, ErrorsAreValuesWithStableCodes) {
    auto db = memory_db();
    auto bad = db.prepare("SELEC nonsense");
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code, ErrorCode::Internal);
    EXPECT_NE(bad.error().message.find("syntax"), std::string::npos);

    ASSERT_TRUE(db.exec("CREATE TABLE u (k INTEGER PRIMARY KEY)"));
    ASSERT_TRUE(db.exec("INSERT INTO u VALUES (1)"));
    auto dup = db.exec("INSERT INTO u VALUES (1)");
    ASSERT_FALSE(dup);
    EXPECT_EQ(dup.error().code, ErrorCode::Constraint);

    auto stmt = db.prepare("INSERT INTO u VALUES (?)");
    ASSERT_TRUE(stmt);
    ASSERT_TRUE(stmt->bind_all(1));
    auto step = stmt->step();
    ASSERT_FALSE(step);
    EXPECT_EQ(step.error().code, ErrorCode::Constraint);
    // The statement is reusable after an error.
    ASSERT_TRUE(stmt->bind_all(2));
    EXPECT_TRUE(stmt->run());
}

TEST(SqliteWrapper, OpenFailureIsAnIoError) {
    OpenOptions options;
    options.create = false;
    auto db = Database::open((std::filesystem::temp_directory_path() / "no_such_dir_chesscpp/x.db").string(), options);
    ASSERT_FALSE(db);
    EXPECT_EQ(db.error().code, ErrorCode::Io);
}

TEST(SqliteWrapper, MovedFromObjectsAreEmpty) {
    auto db = memory_db();
    Database other = std::move(db);
    EXPECT_FALSE(db.is_open());  // NOLINT(bugprone-use-after-move): checking the moved-from state is the point
    EXPECT_TRUE(other.is_open());
    EXPECT_FALSE(db.exec("SELECT 1"));
    EXPECT_TRUE(other.exec("SELECT 1"));
}

TEST(SqliteTransaction, RollsBackWhenNotCommitted) {
    auto db = memory_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (x INTEGER)"));
    {
        auto tx = Transaction::begin(db);
        ASSERT_TRUE(tx);
        ASSERT_TRUE(db.exec("INSERT INTO t VALUES (1)"));
        // leaves the scope without commit(): e.g. an early error return
    }
    EXPECT_EQ(db.query_int("SELECT count(*) FROM t").value(), 0);
}

TEST(SqliteTransaction, CommitPersistsAndFinishesTheGuard) {
    auto db = memory_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (x INTEGER)"));
    {
        auto tx = Transaction::begin(db);
        ASSERT_TRUE(tx);
        ASSERT_TRUE(db.exec("INSERT INTO t VALUES (1)"));
        ASSERT_TRUE(tx->commit());
        EXPECT_FALSE(tx->commit());    // already finished
        EXPECT_FALSE(tx->rollback());  // and nothing to roll back
    }
    EXPECT_EQ(db.query_int("SELECT count(*) FROM t").value(), 1);
    // No transaction is left open: a new one can begin.
    EXPECT_TRUE(Transaction::begin(db));
}

TEST(SqliteTransaction, RollsBackDuringExceptionUnwinding) {
    auto db = memory_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (x INTEGER)"));
    try {
        auto tx = Transaction::begin(db);
        ASSERT_TRUE(tx);
        ASSERT_TRUE(db.exec("INSERT INTO t VALUES (1)"));
        throw std::runtime_error("boom");
    } catch (const std::runtime_error&) {
    }
    EXPECT_EQ(db.query_int("SELECT count(*) FROM t").value(), 0);
}

TEST(SqliteTransaction, NestsAsASavepoint) {
    auto db = memory_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (x INTEGER)"));
    auto outer = Transaction::begin(db);
    ASSERT_TRUE(outer);
    ASSERT_TRUE(db.exec("INSERT INTO t VALUES (1)"));
    {
        auto inner = Transaction::begin(db);
        ASSERT_TRUE(inner);
        ASSERT_TRUE(db.exec("INSERT INTO t VALUES (2)"));
        // not committed: only the inner insert is undone
    }
    {
        auto inner = Transaction::begin(db);
        ASSERT_TRUE(inner);
        ASSERT_TRUE(db.exec("INSERT INTO t VALUES (3)"));
        ASSERT_TRUE(inner->commit());
    }
    EXPECT_TRUE(db.in_transaction());  // inner commits don't end the outer transaction
    ASSERT_TRUE(outer->commit());
    EXPECT_FALSE(db.in_transaction());
    EXPECT_EQ(db.query_int("SELECT sum(x) FROM t").value(), 4);
}

TEST(SqliteTransaction, OuterRollbackUndoesCommittedInnerWork) {
    auto db = memory_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (x INTEGER)"));
    {
        auto outer = Transaction::begin(db);
        ASSERT_TRUE(outer);
        auto inner = Transaction::begin(db);
        ASSERT_TRUE(inner);
        ASSERT_TRUE(db.exec("INSERT INTO t VALUES (1)"));
        ASSERT_TRUE(inner->commit());
    }  // outer not committed
    EXPECT_EQ(db.query_int("SELECT count(*) FROM t").value(), 0);
}

// ---------------------------------------------------------------------------
// Migrations
// ---------------------------------------------------------------------------

TEST(Migrations, FreshDatabaseGetsEveryMigration) {
    auto db = memory_db();
    EXPECT_EQ(schema_version(db).value(), 0);
    auto applied = migrate(db, game_db_migrations());
    ASSERT_TRUE(applied) << applied.error().what();
    EXPECT_EQ(*applied, static_cast<int>(game_db_migrations().size()));
    EXPECT_EQ(schema_version(db).value(), game_db_migrations().back().version);
    EXPECT_TRUE(db.exec("SELECT id, event FROM games"));  // the v4 column exists
}

TEST(Migrations, AreIdempotent) {
    auto db = memory_db();
    ASSERT_TRUE(migrate(db, game_db_migrations()));
    auto again = migrate(db, game_db_migrations());
    ASSERT_TRUE(again);
    EXPECT_EQ(*again, 0);
    EXPECT_EQ(db.query_int("SELECT count(*) FROM schema_migrations").value(),
              static_cast<int>(game_db_migrations().size()));
}

TEST(Migrations, UpgradeAppliesOnlyTheMissingOnes) {
    TempDbFile file;
    const auto all = game_db_migrations();
    {
        auto db = Database::open(file.path());
        ASSERT_TRUE(db);
        ASSERT_EQ(migrate(*db, all.first(2)).value(), 2);  // "an older program" created this file
        ASSERT_TRUE(db->exec("INSERT INTO games(start_fen) VALUES ('x')"));
    }
    auto db = Database::open(file.path());
    ASSERT_TRUE(db);
    EXPECT_EQ(migrate(*db, all).value(), static_cast<int>(all.size()) - 2);
    // Existing rows got the new column's default.
    auto s = db->prepare("SELECT event FROM games");
    ASSERT_TRUE(s && s->step().value());
    EXPECT_EQ(s->column_text(0), "");
}

TEST(Migrations, RefuseADatabaseFromANewerProgram) {
    auto db = memory_db();
    ASSERT_TRUE(migrate(db, game_db_migrations()));
    auto older = migrate(db, game_db_migrations().first(2));
    ASSERT_FALSE(older);
    EXPECT_EQ(older.error().code, ErrorCode::Schema);
}

TEST(Migrations, RejectOutOfOrderLists) {
    auto db = memory_db();
    const Migration list[] = {{2, "two", "CREATE TABLE a (x)"}, {1, "one", "CREATE TABLE b (x)"}};
    auto r = migrate(db, list);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code, ErrorCode::Schema);
}

TEST(Migrations, AFailingMigrationLeavesNoTrace) {
    auto db = memory_db();
    const Migration list[] = {
        {1, "ok", "CREATE TABLE a (x INTEGER)"},
        {2, "half broken", "CREATE TABLE b (x INTEGER); THIS IS NOT SQL;"},
    };
    auto r = migrate(db, list);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code, ErrorCode::Schema);
    EXPECT_EQ(schema_version(db).value(), 1);
    // Table b was created inside the failed migration's transaction: rolled back.
    EXPECT_EQ(db.query_int("SELECT count(*) FROM sqlite_master WHERE name = 'b'").value(), 0);
}

// ---------------------------------------------------------------------------
// Helpers shared by the backends
// ---------------------------------------------------------------------------

TEST(RepositoryHelpers, PositionKeyDropsTheMoveCounters) {
    EXPECT_EQ(position_key("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"),
              "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -");
    EXPECT_EQ(position_key("8/8/8/8/8/8/8/K6k b - - 12 80"), "8/8/8/8/8/8/8/K6k b - -");
}

TEST(RepositoryHelpers, NormalizeMovesAcceptsSanAndUci) {
    const std::vector<std::string> mixed{"e4", "e7e5", "Nf3", "b8c6", "Bb5"};
    auto uci = normalize_moves(chess::StartFen, mixed);
    ASSERT_TRUE(uci) << uci.error().what();
    EXPECT_EQ(*uci, (std::vector<std::string>{"e2e4", "e7e5", "g1f3", "b8c6", "f1b5"}));

    const std::vector<std::string> illegal{"e4", "e4"};
    auto bad = normalize_moves(chess::StartFen, illegal);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code, ErrorCode::InvalidArgument);
    EXPECT_NE(bad.error().message.find("move 2"), std::string::npos);
}

// ---------------------------------------------------------------------------
// The repository contract, run against every backend
// ---------------------------------------------------------------------------

struct Backend {
    std::string name;
    std::function<Result<std::unique_ptr<GameRepository>>()> open;
};
// So GoogleTest (and the CTest names) show "sqlite" instead of the raw bytes.
void PrintTo(const Backend& backend, std::ostream* os) { *os << backend.name; }

std::vector<Backend> backends() {
    std::vector<Backend> list;
    list.push_back({"sqlite", []() -> Result<std::unique_ptr<GameRepository>> {
                        auto r = SqliteRepository::open(":memory:");
                        if (!r) return std::unexpected(r.error());
                        return std::unique_ptr<GameRepository>(std::move(*r));
                    }});
    list.push_back({"postgres", [] { return open_postgres_repository(std::getenv("CHESSCPP_PG_URL")); }});
    return list;
}

class RepositoryContract : public ::testing::TestWithParam<Backend> {
protected:
    void SetUp() override {
        if (GetParam().name == "postgres") {
            if (!std::getenv("CHESSCPP_PG_URL")) GTEST_SKIP() << "set CHESSCPP_PG_URL to run the PostgreSQL tests";
            if (!postgres_available()) GTEST_SKIP() << "this build has no PostgreSQL backend";
        }
        auto r = GetParam().open();
        ASSERT_TRUE(r) << r.error().what();
        repo = std::move(*r);
    }
    StorageStats stats() {
        auto s = repo->stats();
        EXPECT_TRUE(s) << s.error().what();
        return s.value_or(StorageStats{});
    }
    std::unique_ptr<GameRepository> repo;
};

TEST_P(RepositoryContract, StoresAndReadsBackAGame) {
    auto game = game_of({"e2e4", "e7e5", "g1f3"});
    game.event = "Club night";
    auto id = repo->add_game(game);
    ASSERT_TRUE(id) << id.error().what();
    auto back = repo->get_game(*id);
    ASSERT_TRUE(back && *back);
    EXPECT_EQ((*back)->id, *id);
    EXPECT_EQ((*back)->white, "Alice");
    EXPECT_EQ((*back)->event, "Club night");
    EXPECT_EQ((*back)->moves, game.moves);
    EXPECT_EQ((*back)->start_fen, game.start_fen);
    EXPECT_TRUE(std::regex_match((*back)->created_at, std::regex(R"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ)")))
        << (*back)->created_at;
}

TEST_P(RepositoryContract, MissingGameIsAnEmptyOptionalNotAnError) {
    auto none = repo->get_game(987654321);
    ASSERT_TRUE(none);
    EXPECT_FALSE(*none);
}

TEST_P(RepositoryContract, IllegalGamesAreRejectedAndNothingIsWritten) {
    const auto before = stats();
    auto bad_move = repo->add_game(game_of({"e2e4", "e2e4"}));
    ASSERT_FALSE(bad_move);
    EXPECT_EQ(bad_move.error().code, ErrorCode::InvalidArgument);
    auto bad_result = repo->add_game(game_of({"e2e4"}, "white won"));
    ASSERT_FALSE(bad_result);
    EXPECT_EQ(bad_result.error().code, ErrorCode::InvalidArgument);
    const auto after = stats();
    EXPECT_EQ(after.games, before.games);
    EXPECT_EQ(after.positions, before.positions);
    EXPECT_EQ(after.pending_events, before.pending_events);
}

TEST_P(RepositoryContract, AddGameWritesGamePositionsAndEventTogether) {
    const auto before = stats();
    ASSERT_TRUE(repo->add_game(game_of({"e2e4", "e7e5", "g1f3", "b8c6"}, "1/2-1/2")));
    const auto after = stats();
    EXPECT_EQ(after.games, before.games + 1);
    EXPECT_EQ(after.positions, before.positions + 5);  // start + 4 plies
    EXPECT_EQ(after.pending_events, before.pending_events + 1);
    EXPECT_EQ(after.schema_version, game_db_migrations().back().version);
}

TEST_P(RepositoryContract, ListsNewestFirstWithPaging) {
    auto first = repo->add_game(game_of({"d2d4"}));
    auto second = repo->add_game(game_of({"c2c4"}));
    ASSERT_TRUE(first && second);
    auto page = repo->list_games(2);
    ASSERT_TRUE(page);
    ASSERT_EQ(page->size(), 2u);
    EXPECT_EQ((*page)[0].id, *second);
    EXPECT_EQ((*page)[1].id, *first);
    auto next = repo->list_games(1, 1);
    ASSERT_TRUE(next);
    ASSERT_EQ(next->size(), 1u);
    EXPECT_EQ((*next)[0].id, *first);
}

TEST_P(RepositoryContract, FindsTranspositionsRegardlessOfMoveCounters) {
    // Same position after 4 plies, reached in different orders (and with
    // different halfmove clocks: 2 vs 1).
    auto a = repo->add_game(game_of({"e2e4", "e7e5", "g1f3", "b8c6"}));
    auto b = repo->add_game(game_of({"g1f3", "e7e5", "e2e4", "b8c6"}));
    auto c = repo->add_game(game_of({"d2d4", "d7d5"}));
    ASSERT_TRUE(a && b && c);
    auto ids = repo->find_games_with_position(
        "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3");
    ASSERT_TRUE(ids);
    EXPECT_NE(std::ranges::find(*ids, *a), ids->end());
    EXPECT_NE(std::ranges::find(*ids, *b), ids->end());
    EXPECT_EQ(std::ranges::find(*ids, *c), ids->end());
}

TEST_P(RepositoryContract, AnalysisCacheKeepsEveryDepthAndReturnsTheDeepest) {
    const std::string fen = "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1";
    ASSERT_TRUE(repo->put_analysis({fen, 10, 120, std::nullopt, "e2e4", "e2e4 e8d7"}));
    ASSERT_TRUE(repo->put_analysis({fen, 20, 150, std::nullopt, "e1d2", "e1d2"}));

    auto deepest = repo->get_analysis(fen, 0);
    ASSERT_TRUE(deepest && *deepest);
    EXPECT_EQ((*deepest)->depth, 20);
    EXPECT_EQ((*deepest)->best_move, "e1d2");
    EXPECT_EQ((*deepest)->fen, position_key(fen));

    auto too_deep = repo->get_analysis(fen, 25);
    ASSERT_TRUE(too_deep);
    EXPECT_FALSE(*too_deep);

    // Different move counters, same position: same cache entry.
    auto other_clock = repo->get_analysis("4k3/8/8/8/8/8/4P3/4K3 w - - 7 40", 15);
    ASSERT_TRUE(other_clock && *other_clock);
    EXPECT_EQ((*other_clock)->depth, 20);
}

TEST_P(RepositoryContract, AnalysisUpsertReplacesAndKeepsNulls) {
    const std::string fen = "7k/8/8/8/8/8/8/K5R1 w - - 0 1";
    ASSERT_TRUE(repo->put_analysis({fen, 12, 900, std::nullopt, "g1g7", ""}));
    ASSERT_TRUE(repo->put_analysis({fen, 12, std::nullopt, 3, "g1g6", "g1g6 h8h7"}));
    auto a = repo->get_analysis(fen, 12);
    ASSERT_TRUE(a && *a);
    EXPECT_EQ((*a)->score_cp, std::nullopt);
    EXPECT_EQ((*a)->mate, 3);
    EXPECT_EQ((*a)->best_move, "g1g6");
    EXPECT_EQ((*a)->pv, "g1g6 h8h7");
}

TEST_P(RepositoryContract, OutboxDeliversEachSavedGame) {
    // Drain whatever earlier tests left (a shared PostgreSQL database).
    OutboxDispatcher drain(*repo, [](const OutboxEvent&) { return true; });
    while (drain.dispatch_once().value_or(0) > 0) {
    }
    auto id = repo->add_game(game_of({"e2e4"}, "1-0"));
    ASSERT_TRUE(id);
    std::vector<OutboxEvent> published;
    OutboxDispatcher dispatcher(*repo, [&](const OutboxEvent& e) {
        published.push_back(e);
        return true;
    });
    EXPECT_EQ(dispatcher.dispatch_once().value(), 1);
    ASSERT_EQ(published.size(), 1u);
    EXPECT_EQ(published[0].topic, "game.saved");
    EXPECT_NE(published[0].payload.find(std::format("\"game_id\":{}", *id)), std::string::npos);
    EXPECT_EQ(dispatcher.dispatch_once().value(), 0);  // nothing left
    EXPECT_EQ(stats().pending_events, 0);
}

INSTANTIATE_TEST_SUITE_P(Backends, RepositoryContract, ::testing::ValuesIn(backends()),
                         [](const auto& info) { return info.param.name; });

// ---------------------------------------------------------------------------
// The outbox: at-least-once delivery, idempotent consumer
// ---------------------------------------------------------------------------

// Forwards to a real repository, but can fail mark_dispatched (a crash
// between "published" and "marked").
class FlakyRepository final : public GameRepository {
public:
    explicit FlakyRepository(GameRepository& inner) : inner_(inner) {}
    int fail_marks = 0;

    Result<GameId> add_game(const GameRecord& g) override { return inner_.add_game(g); }
    Result<std::optional<GameRecord>> get_game(GameId id) override { return inner_.get_game(id); }
    Result<std::vector<GameRecord>> list_games(int l, int o) override { return inner_.list_games(l, o); }
    Result<std::vector<GameId>> find_games_with_position(std::string_view f) override {
        return inner_.find_games_with_position(f);
    }
    Result<void> put_analysis(const AnalysisRecord& a) override { return inner_.put_analysis(a); }
    Result<std::optional<AnalysisRecord>> get_analysis(std::string_view f, int d) override {
        return inner_.get_analysis(f, d);
    }
    Result<std::vector<OutboxEvent>> pending_events(int l) override { return inner_.pending_events(l); }
    Result<void> mark_dispatched(std::int64_t id) override {
        if (fail_marks > 0) {
            --fail_marks;
            return fail(ErrorCode::Io, "simulated crash after publishing");
        }
        return inner_.mark_dispatched(id);
    }
    Result<void> record_failed_attempt(std::int64_t id) override { return inner_.record_failed_attempt(id); }
    Result<StorageStats> stats() override { return inner_.stats(); }

private:
    GameRepository& inner_;
};

std::unique_ptr<SqliteRepository> memory_repo() {
    auto r = SqliteRepository::open(":memory:");
    EXPECT_TRUE(r) << r.error().what();
    return std::move(*r);
}

TEST(Outbox, AFailedPublishStopsTheBatchAndIsRetriedInOrder) {
    auto repo = memory_repo();
    for (int i = 0; i < 3; ++i) ASSERT_TRUE(repo->add_game(game_of({"e2e4"})));
    std::vector<std::int64_t> seen;
    bool down = true;
    OutboxDispatcher dispatcher(*repo, [&](const OutboxEvent& e) {
        if (down && e.id == 2) throw std::runtime_error("broker unavailable");
        seen.push_back(e.id);
        return true;
    });
    EXPECT_EQ(dispatcher.dispatch_once().value(), 1);  // event 1, then 2 fails
    auto pending = repo->pending_events(10);
    ASSERT_TRUE(pending);
    ASSERT_EQ(pending->size(), 2u);
    EXPECT_EQ((*pending)[0].attempts, 1);
    down = false;
    EXPECT_EQ(dispatcher.dispatch_once().value(), 2);
    EXPECT_EQ(seen, (std::vector<std::int64_t>{1, 2, 3}));
}

TEST(Outbox, AtLeastOnceDeliveryPlusAnIdempotentConsumerAppliesOnce) {
    auto producer = memory_repo();
    FlakyRepository flaky(*producer);
    ASSERT_TRUE(producer->add_game(game_of({"e2e4"}, "1-0")));
    ASSERT_TRUE(producer->add_game(game_of({"d2d4"}, "0-1")));

    // The consumer has its own database: a counter of games received.
    auto consumer_db = memory_db();
    ASSERT_TRUE(consumer_db.exec("CREATE TABLE received (n INTEGER); INSERT INTO received VALUES (0)"));
    auto consumer = IdempotentConsumer::open(consumer_db);
    ASSERT_TRUE(consumer);
    int deliveries = 0;
    OutboxDispatcher dispatcher(flaky, [&](const OutboxEvent& e) {
        ++deliveries;
        auto applied = consumer->handle(e, [](Database& db) { return db.exec("UPDATE received SET n = n + 1"); });
        return applied.has_value();
    });

    flaky.fail_marks = 1;  // the first event is published, then "we crash"
    EXPECT_FALSE(dispatcher.dispatch_once());
    EXPECT_EQ(dispatcher.dispatch_once().value(), 2);  // event 1 again, then event 2
    EXPECT_EQ(deliveries, 3);                          // one duplicate delivery ...
    EXPECT_EQ(consumer_db.query_int("SELECT n FROM received").value(), 2);  // ... applied once
    EXPECT_EQ(producer->pending_events(10).value().size(), 0u);
}

TEST(Outbox, ConsumerRetriesAfterAFailedApply) {
    auto db = memory_db();
    auto consumer = IdempotentConsumer::open(db);
    ASSERT_TRUE(consumer);
    const OutboxEvent event{7, "game.saved", "{}", 0};
    auto failed = consumer->handle(event, [](Database&) -> Result<void> { return fail(ErrorCode::Io, "disk"); });
    EXPECT_FALSE(failed);
    int applied = 0;
    auto ok = consumer->handle(event, [&](Database&) -> Result<void> {
        ++applied;
        return {};
    });
    ASSERT_TRUE(ok);
    EXPECT_TRUE(*ok);  // not marked as processed by the failed attempt
    EXPECT_FALSE(consumer->handle(event, [&](Database&) -> Result<void> { return {}; }).value());
    EXPECT_EQ(applied, 1);
}

TEST(Outbox, BackgroundDispatcherStopsPromptly) {
    auto repo = memory_repo();
    ASSERT_TRUE(repo->add_game(game_of({"e2e4"})));
    std::atomic<int> published{0};
    OutboxDispatcher dispatcher(*repo, [&](const OutboxEvent&) {
        ++published;
        return true;
    });
    const auto start = std::chrono::steady_clock::now();
    {
        std::jthread worker([&](std::stop_token stop) { dispatcher.run(stop, 10s); });
        while (published == 0) std::this_thread::sleep_for(1ms);
    }  // ~jthread requests stop and joins: must not wait out the 10 s interval
    EXPECT_LT(std::chrono::steady_clock::now() - start, 5s);
    EXPECT_EQ(published, 1);
}

// ---------------------------------------------------------------------------
// LRU cache
// ---------------------------------------------------------------------------

TEST(LruCache, EvictsTheLeastRecentlyUsed) {
    LruCache<std::string, int> cache(2);
    cache.put("a", 1);
    cache.put("b", 2);
    EXPECT_EQ(cache.get("a"), 1);  // "a" is now the most recent
    cache.put("c", 3);             // evicts "b"
    EXPECT_FALSE(cache.contains("b"));
    EXPECT_EQ(cache.get("a"), 1);
    EXPECT_EQ(cache.get("c"), 3);
    EXPECT_EQ(cache.size(), 2u);
    EXPECT_EQ(cache.stats().evictions, 1u);
}

TEST(LruCache, PutRefreshesAndReplaces) {
    LruCache<int, std::string> cache(2);
    cache.put(1, "one");
    cache.put(2, "two");
    cache.put(1, "uno");  // update: 1 becomes most recent, nothing evicted
    EXPECT_EQ(cache.size(), 2u);
    cache.put(3, "three");  // evicts 2
    EXPECT_EQ(cache.get(1), "uno");
    EXPECT_EQ(cache.get(2), std::nullopt);
    EXPECT_EQ(cache.stats().evictions, 1u);
}

TEST(LruCache, CountsHitsAndMisses) {
    LruCache<int, int> cache(4);
    cache.put(1, 10);
    (void)cache.get(1);
    (void)cache.get(1);
    (void)cache.get(2);
    EXPECT_EQ(cache.stats().hits, 2u);
    EXPECT_EQ(cache.stats().misses, 1u);
    EXPECT_NEAR(cache.stats().hit_rate(), 2.0 / 3.0, 1e-9);
    EXPECT_EQ(cache.peek(1), 10);  // peek is not a use
    EXPECT_EQ(cache.stats().hits, 2u);
}

TEST(LruCache, EraseAndClear) {
    LruCache<int, int> cache(3);
    cache.put(1, 1);
    cache.put(2, 2);
    EXPECT_TRUE(cache.erase(1));
    EXPECT_FALSE(cache.erase(1));
    cache.put(3, 3);
    cache.put(4, 4);  // room for it: 1 was erased
    EXPECT_EQ(cache.stats().evictions, 0u);
    cache.clear();
    EXPECT_EQ(cache.size(), 0u);
    cache.put(5, 5);
    EXPECT_EQ(cache.get(5), 5);
}

TEST(LruCache, CapacityOneKeepsTheLatest) {
    LruCache<int, int> cache(1);
    for (int i = 0; i < 100; ++i) cache.put(i, i);
    EXPECT_EQ(cache.size(), 1u);
    EXPECT_EQ(cache.get(99), 99);
    EXPECT_EQ(cache.stats().evictions, 99u);
}

TEST(ConcurrentLruCache, ManyThreadsKeepItConsistent) {
    ConcurrentLruCache<int, int> cache(64);
    std::vector<std::jthread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&cache, t] {
            for (int i = 0; i < 5000; ++i) {
                const int key = (i * 7 + t) % 200;
                if (auto v = cache.get(key)) {
                    EXPECT_EQ(*v, key * 2);  // never a torn or foreign value
                } else {
                    cache.put(key, key * 2);
                }
            }
        });
    }
    threads.clear();  // join
    EXPECT_LE(cache.size(), 64u);
    const auto s = cache.stats();
    EXPECT_EQ(s.hits + s.misses, 8u * 5000u);
}

// ---------------------------------------------------------------------------
// Analysis cache (LRU in front of the repository)
// ---------------------------------------------------------------------------

TEST(AnalysisCache, ReadsThroughAndWritesThrough) {
    auto repo = memory_repo();
    const std::string fen = "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1";
    ASSERT_TRUE(repo->put_analysis({fen, 18, 80, std::nullopt, "e1d2", ""}));

    AnalysisCache cache(*repo, 16);
    auto first = cache.get(fen, 10);  // miss: read from the database
    ASSERT_TRUE(first && *first);
    EXPECT_EQ((*first)->depth, 18);
    auto second = cache.get(fen, 10);  // hit
    ASSERT_TRUE(second && *second);
    EXPECT_EQ(cache.stats().hits, 1u);
    EXPECT_EQ(cache.stats().misses, 1u);

    // Write-through: deeper analysis reaches both the database and the cache.
    ASSERT_TRUE(cache.put({fen, 25, 95, std::nullopt, "e2e4", ""}));
    EXPECT_EQ(repo->get_analysis(fen, 25).value()->depth, 25);
    EXPECT_EQ(cache.get(fen, 20).value()->depth, 25);
    EXPECT_EQ(cache.stats().hits, 2u);

    // A shallower result does not replace the deeper one in memory.
    ASSERT_TRUE(cache.put({fen, 5, 0, std::nullopt, "e1f1", ""}));
    EXPECT_EQ(cache.get(fen, 0).value()->depth, 25);
}

TEST(AnalysisCache, InvalidateForcesARead) {
    auto repo = memory_repo();
    const std::string fen = "7k/8/8/8/8/8/8/K5R1 w - - 0 1";
    AnalysisCache cache(*repo, 4);
    ASSERT_TRUE(cache.put({fen, 10, 500, std::nullopt, "g1g7", ""}));
    // Someone else rewrites the row behind the cache's back ...
    ASSERT_TRUE(repo->put_analysis({fen, 10, std::nullopt, 2, "g1g6", ""}));
    EXPECT_EQ(cache.get(fen, 0).value()->best_move, "g1g7");  // stale
    cache.invalidate(fen);
    EXPECT_EQ(cache.get(fen, 0).value()->best_move, "g1g6");  // fresh
}

// ---------------------------------------------------------------------------
// Connection pool
// ---------------------------------------------------------------------------

struct FakeConn {
    int id;
};

TEST(ConnectionPool, NeverOpensMoreThanMaxAndReusesConnections) {
    std::atomic<int> created{0};
    ConnectionPool<FakeConn> pool([&]() -> Result<std::unique_ptr<FakeConn>> {
        return std::make_unique<FakeConn>(FakeConn{created++});
    }, 3);
    std::atomic<int> in_use{0}, peak{0};
    std::vector<std::jthread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 50; ++i) {
                auto lease = pool.acquire(5s);
                ASSERT_TRUE(lease);
                const int now = ++in_use;
                int old = peak.load();
                while (now > old && !peak.compare_exchange_weak(old, now)) {
                }
                std::this_thread::yield();
                --in_use;
            }
        });
    }
    threads.clear();
    EXPECT_LE(peak.load(), 3);
    EXPECT_LE(created.load(), 3);
    EXPECT_EQ(pool.open_count(), static_cast<std::size_t>(created.load()));
    EXPECT_EQ(pool.idle_count(), pool.open_count());
}

TEST(ConnectionPool, TimesOutWhenExhausted) {
    ConnectionPool<FakeConn> pool([]() -> Result<std::unique_ptr<FakeConn>> { return std::make_unique<FakeConn>(); },
                                  1);
    auto held = pool.acquire(1s);
    ASSERT_TRUE(held);
    auto second = pool.acquire(30ms);
    ASSERT_FALSE(second);
    EXPECT_EQ(second.error().code, ErrorCode::Timeout);
}

TEST(ConnectionPool, AReleasedConnectionWakesAWaiter) {
    ConnectionPool<FakeConn> pool([]() -> Result<std::unique_ptr<FakeConn>> { return std::make_unique<FakeConn>(); },
                                  1);
    auto held = std::make_optional(pool.acquire(1s).value());
    std::jthread waiter([&] { EXPECT_TRUE(pool.acquire(5s)); });
    std::this_thread::sleep_for(20ms);
    held.reset();  // return it: the waiter gets it
}

TEST(ConnectionPool, DiscardAndFactoryFailuresFreeTheSlot) {
    bool fail_next = true;
    ConnectionPool<FakeConn> pool([&]() -> Result<std::unique_ptr<FakeConn>> {
        if (std::exchange(fail_next, false)) return fail(ErrorCode::Unavailable, "server down");
        return std::make_unique<FakeConn>();
    }, 1);
    auto failed = pool.acquire(100ms);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error().code, ErrorCode::Unavailable);
    EXPECT_EQ(pool.open_count(), 0u);
    {
        auto lease = pool.acquire(100ms);
        ASSERT_TRUE(lease);
        lease->discard();  // broken: don't give it back
    }
    EXPECT_EQ(pool.open_count(), 0u);
    EXPECT_EQ(pool.idle_count(), 0u);
    EXPECT_TRUE(pool.acquire(100ms));
}

TEST(ConnectionPool, PooledSqliteRepositoriesShareOneFile) {
    TempDbFile file;
    ASSERT_TRUE(SqliteRepository::open(file.path()));  // create + migrate once, up front
    ConnectionPool<SqliteRepository> pool([&] { return SqliteRepository::open(file.path()); }, 4);
    std::vector<std::jthread> threads;
    std::atomic<int> failures{0};
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 10; ++i) {
                auto repo = pool.acquire(5s);
                if (!repo || !(*repo)->add_game(game_of({"e2e4", "e7e5"}))) ++failures;
            }
        });
    }
    threads.clear();
    EXPECT_EQ(failures.load(), 0);
    auto repo = pool.acquire(1s);
    ASSERT_TRUE(repo);
    auto st = (*repo)->stats();
    ASSERT_TRUE(st);
    EXPECT_EQ(st->games, 40);
    EXPECT_EQ(st->positions, 120);
    EXPECT_EQ(st->pending_events, 40);
}

// ---------------------------------------------------------------------------
// JSON import / export
// ---------------------------------------------------------------------------

#ifdef CHESSCPP_HAS_JSON
TEST(JsonIo, RoundTrips) {
    auto g = game_of({"e2e4", "c7c5"}, "0-1");
    g.event = "Blitz";
    g.id = 3;
    const std::vector<GameRecord> games{g};
    auto back = import_games_json(export_games_json(games));
    ASSERT_TRUE(back) << back.error().what();
    ASSERT_EQ(back->size(), 1u);
    EXPECT_EQ((*back)[0].white, "Alice");
    EXPECT_EQ((*back)[0].event, "Blitz");
    EXPECT_EQ((*back)[0].result, "0-1");
    EXPECT_EQ((*back)[0].moves, g.moves);
}

TEST(JsonIo, IsTolerantOfUnknownAndMissingFields) {
    auto games = import_games_json(R"({
        "format": "chesscpp.games", "version": 1, "exported_by": "a newer program",
        "games": [ { "moves": "e4 e5 Nf3", "time_control": "5+0" },
                   { "white": "Carol", "start_fen": "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1", "moves": ["e2e4"] } ] })");
    ASSERT_TRUE(games) << games.error().what();
    ASSERT_EQ(games->size(), 2u);
    EXPECT_EQ((*games)[0].moves, (std::vector<std::string>{"e2e4", "e7e5", "g1f3"}));  // SAN -> UCI
    EXPECT_EQ((*games)[0].result, "*");
    EXPECT_EQ((*games)[1].white, "Carol");
}

TEST(JsonIo, RejectsBadInputWithInvalidArgument) {
    for (const char* text : {
             "not json",
             "[]",
             R"({"format": "something else", "version": 1, "games": []})",
             R"({"format": "chesscpp.games", "version": 2, "games": []})",
             R"({"format": "chesscpp.games", "version": "1", "games": []})",
             R"({"format": "chesscpp.games", "version": 1, "games": {}})",
             R"({"format": "chesscpp.games", "version": 1, "games": [{"white": 5}]})",
             R"({"format": "chesscpp.games", "version": 1, "games": [{"moves": ["e2e5"]}]})",
         }) {
        auto r = import_games_json(text);
        ASSERT_FALSE(r) << text;
        EXPECT_EQ(r.error().code, ErrorCode::InvalidArgument) << text;
    }
}
#endif

// ---------------------------------------------------------------------------
// Version
// ---------------------------------------------------------------------------

TEST(Version, IsSemverWithBuildMetadata) {
    EXPECT_EQ(chess::version::semver, std::format("{}.{}.{}", chess::version::major, chess::version::minor,
                                                  chess::version::patch));
    EXPECT_TRUE(std::regex_match(std::string(chess::version::full), std::regex(R"(\d+\.\d+\.\d+\+[0-9a-z]+(-dirty)?)")))
        << chess::version::full;
}

// ---------------------------------------------------------------------------
// Lab measurements (docs/labs/track12.md). Disabled: they measure, they don't
// check. Run them with
//   storage_tests --gtest_also_run_disabled_tests --gtest_filter=StorageLab.*
// ---------------------------------------------------------------------------

double elapsed_ms(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

TEST(StorageLab, DISABLED_CommitCost) {
    constexpr int rows = 2000;
    std::cout << std::format("{:<10} {:<8} {:>18} {:>18}\n", "journal", "sync", "commit per row", "one transaction");
    for (const char* journal : {"DELETE", "WAL"}) {
        for (const char* sync : {"FULL", "NORMAL"}) {
            TempDbFile file;
            OpenOptions options;
            options.wal = false;
            auto db = Database::open(file.path(), options);
            ASSERT_TRUE(db);
            ASSERT_TRUE(db->exec(std::format("PRAGMA journal_mode = {}; PRAGMA synchronous = {};"
                                             "CREATE TABLE t (x INTEGER, s TEXT)",
                                             journal, sync)));
            auto insert = db->prepare("INSERT INTO t VALUES (?, ?)");
            ASSERT_TRUE(insert);
            auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < rows; ++i) {  // autocommit: one transaction per row
                ASSERT_TRUE(insert->bind_all(i, "some text"));
                ASSERT_TRUE(insert->run());
            }
            const double each = elapsed_ms(start);
            start = std::chrono::steady_clock::now();
            {
                auto tx = Transaction::begin(*db);
                ASSERT_TRUE(tx);
                for (int i = 0; i < rows; ++i) {
                    ASSERT_TRUE(insert->bind_all(i, "some text"));
                    ASSERT_TRUE(insert->run());
                }
                ASSERT_TRUE(tx->commit());
            }
            const double batched = elapsed_ms(start);
            std::cout << std::format("{:<10} {:<8} {:>12.1f} ms {:>15.1f} ms   ({} rows)\n", journal, sync, each,
                                     batched, rows);
        }
    }
}

TEST(StorageLab, DISABLED_NPlusOne) {
    auto repo = memory_repo();
    auto& db = repo->database();
    constexpr int games = 2000;
    {
        auto tx = Transaction::begin(db);
        ASSERT_TRUE(tx);
        for (int i = 0; i < games; ++i) ASSERT_TRUE(repo->add_game(game_of({"e2e4", "e7e5", "g1f3", "b8c6"})));
        ASSERT_TRUE(tx->commit());
    }
    // N+1: one query for the list, then one query per game.
    auto start = std::chrono::steady_clock::now();
    std::int64_t total = 0;
    {
        auto list = db.prepare("SELECT id FROM games");
        auto count = db.prepare("SELECT count(*) FROM positions WHERE game_id = ?");
        ASSERT_TRUE(list && count);
        while (list->step().value()) {
            ASSERT_TRUE(count->bind_all(list->column_int(0)));
            ASSERT_TRUE(count->step().value());
            total += count->column_int(0);
        }
    }
    const double n_plus_one = elapsed_ms(start);
    // One query with GROUP BY.
    start = std::chrono::steady_clock::now();
    std::int64_t total2 = 0;
    {
        auto grouped = db.prepare("SELECT game_id, count(*) FROM positions GROUP BY game_id");
        ASSERT_TRUE(grouped);
        while (grouped->step().value()) total2 += grouped->column_int(1);
    }
    const double one_query = elapsed_ms(start);
    EXPECT_EQ(total, total2);
    std::cout << std::format("{} games: N+1 queries {:.2f} ms, one GROUP BY {:.2f} ms\n", games, n_plus_one, one_query);
    std::cout << "With a network round trip of 0.5 ms per query (PostgreSQL on another host), N+1 would add "
              << std::format("{:.0f} ms.\n", games * 0.5);
}

}  // namespace

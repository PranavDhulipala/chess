#include "storage/sqlite_repository.hpp"

#include <format>

#include "storage/migrations.hpp"

namespace chess::storage {

namespace {

// A cached statement keeps its read snapshot (and lock) until it is reset,
// so every use resets it on the way out, whatever path we leave by.
struct ResetOnExit {
    Statement* stmt;
    ~ResetOnExit() { stmt->reset(); }
};

bool valid_result(std::string_view r) { return r == "1-0" || r == "0-1" || r == "1/2-1/2" || r == "*"; }

constexpr std::string_view kGameColumns = "id, white, black, event, result, start_fen, moves, created_at";

GameRecord read_game(const Statement& s) {
    GameRecord g;
    g.id = s.column_int(0);
    g.white = s.column_text(1);
    g.black = s.column_text(2);
    g.event = s.column_text(3);
    g.result = s.column_text(4);
    g.start_fen = s.column_text(5);
    g.moves = split_words(s.column_text(6));
    g.created_at = s.column_text(7);
    return g;
}

}  // namespace

Result<std::unique_ptr<SqliteRepository>> SqliteRepository::open(const std::string& path, OpenOptions options) {
    auto db = Database::open(path, options);
    if (!db) return std::unexpected(db.error());
    if (!options.read_only) {
        if (auto r = migrate(*db, game_db_migrations()); !r) return std::unexpected(r.error());
    }
    return std::unique_ptr<SqliteRepository>(new SqliteRepository(std::move(*db)));
}

Result<Statement*> SqliteRepository::statement(const std::string& sql) {
    if (auto it = statements_.find(sql); it != statements_.end()) return &it->second;
    auto stmt = db_.prepare(sql);
    if (!stmt) return std::unexpected(stmt.error());
    return &statements_.emplace(sql, std::move(*stmt)).first->second;
}

Result<GameId> SqliteRepository::add_game(const GameRecord& game) {
    if (!valid_result(game.result))
        return fail(ErrorCode::InvalidArgument, std::format("bad result '{}'", game.result));
    // Validate (and compute every position) before touching the database.
    auto fens = game_fens(game);
    if (!fens) return std::unexpected(fens.error());

    // BEGIN SOLUTION(track12): In one transaction: insert the game, one positions row per ply (position_key of each FEN), and a "game.saved" outbox event; commit. Any error returns early and the guard rolls back.
    auto tx = Transaction::begin(db_);
    if (!tx) return std::unexpected(tx.error());

    auto insert_game = statement(
        "INSERT INTO games(white, black, event, result, start_fen, moves) VALUES (?, ?, ?, ?, ?, ?)");
    if (!insert_game) return std::unexpected(insert_game.error());
    {
        ResetOnExit guard{*insert_game};
        if (auto r = (*insert_game)->bind_all(game.white, game.black, game.event, game.result, game.start_fen,
                                              join_words(game.moves));
            !r)
            return std::unexpected(r.error());
        if (auto r = (*insert_game)->run(); !r) return std::unexpected(r.error());
    }
    const GameId id = db_.last_insert_rowid();

    auto insert_position = statement("INSERT INTO positions(game_id, ply, fen) VALUES (?, ?, ?)");
    if (!insert_position) return std::unexpected(insert_position.error());
    for (std::size_t ply = 0; ply < fens->size(); ++ply) {
        ResetOnExit guard{*insert_position};
        if (auto r = (*insert_position)->bind_all(id, ply, position_key((*fens)[ply])); !r)
            return std::unexpected(r.error());
        if (auto r = (*insert_position)->run(); !r) return std::unexpected(r.error());
    }

    auto insert_event = statement("INSERT INTO outbox(topic, payload) VALUES (?, ?)");
    if (!insert_event) return std::unexpected(insert_event.error());
    {
        ResetOnExit guard{*insert_event};
        const auto payload =
            std::format(R"({{"game_id":{},"result":"{}","plies":{}}})", id, game.result, game.moves.size());
        if (auto r = (*insert_event)->bind_all("game.saved", payload); !r) return std::unexpected(r.error());
        if (auto r = (*insert_event)->run(); !r) return std::unexpected(r.error());
    }

    if (auto r = tx->commit(); !r) return std::unexpected(r.error());
    return id;
    // STUB (void)fens;
    // STUB return not_implemented();
    // END SOLUTION
}

Result<std::optional<GameRecord>> SqliteRepository::get_game(GameId id) {
    auto s = statement(std::format("SELECT {} FROM games WHERE id = ?", kGameColumns));
    if (!s) return std::unexpected(s.error());
    ResetOnExit guard{*s};
    if (auto r = (*s)->bind_all(id); !r) return std::unexpected(r.error());
    auto row = (*s)->step();
    if (!row) return std::unexpected(row.error());
    if (!*row) return std::optional<GameRecord>{};
    return std::optional<GameRecord>{read_game(**s)};
}

Result<std::vector<GameRecord>> SqliteRepository::list_games(int limit, int offset) {
    auto s = statement(std::format("SELECT {} FROM games ORDER BY id DESC LIMIT ? OFFSET ?", kGameColumns));
    if (!s) return std::unexpected(s.error());
    ResetOnExit guard{*s};
    if (auto r = (*s)->bind_all(limit, offset); !r) return std::unexpected(r.error());
    std::vector<GameRecord> games;
    while (true) {
        auto row = (*s)->step();
        if (!row) return std::unexpected(row.error());
        if (!*row) break;
        games.push_back(read_game(**s));
    }
    return games;
}

Result<std::vector<GameId>> SqliteRepository::find_games_with_position(std::string_view fen) {
    auto s = statement("SELECT DISTINCT game_id FROM positions WHERE fen = ? ORDER BY game_id");
    if (!s) return std::unexpected(s.error());
    ResetOnExit guard{*s};
    if (auto r = (*s)->bind_all(position_key(fen)); !r) return std::unexpected(r.error());
    std::vector<GameId> ids;
    while (true) {
        auto row = (*s)->step();
        if (!row) return std::unexpected(row.error());
        if (!*row) break;
        ids.push_back((*s)->column_int(0));
    }
    return ids;
}

Result<void> SqliteRepository::put_analysis(const AnalysisRecord& a) {
    if (a.depth < 0) return fail(ErrorCode::InvalidArgument, "negative depth");
    // An "upsert": insert, or replace the row with the same primary key.
    auto s = statement(R"sql(
INSERT INTO analysis(fen, depth, score_cp, mate, best_move, pv) VALUES (?, ?, ?, ?, ?, ?)
ON CONFLICT(fen, depth) DO UPDATE SET
    score_cp = excluded.score_cp, mate = excluded.mate, best_move = excluded.best_move,
    pv = excluded.pv, updated_at = strftime('%Y-%m-%dT%H:%M:%SZ', 'now'))sql");
    if (!s) return std::unexpected(s.error());
    ResetOnExit guard{*s};
    if (auto r = (*s)->bind_all(position_key(a.fen), a.depth, a.score_cp, a.mate, a.best_move, a.pv); !r)
        return r;
    return (*s)->run();
}

Result<std::optional<AnalysisRecord>> SqliteRepository::get_analysis(std::string_view fen, int min_depth) {
    // BEGIN SOLUTION(track12): Select the deepest row for position_key(fen) with depth >= min_depth (the primary key index serves it); map NULL columns to std::nullopt.
    auto s = statement(R"sql(
SELECT fen, depth, score_cp, mate, best_move, pv FROM analysis
WHERE fen = ? AND depth >= ? ORDER BY depth DESC LIMIT 1)sql");
    if (!s) return std::unexpected(s.error());
    ResetOnExit guard{*s};
    if (auto r = (*s)->bind_all(position_key(fen), min_depth); !r) return std::unexpected(r.error());
    auto row = (*s)->step();
    if (!row) return std::unexpected(row.error());
    if (!*row) return std::optional<AnalysisRecord>{};
    AnalysisRecord a;
    a.fen = (*s)->column_text(0);
    a.depth = static_cast<int>((*s)->column_int(1));
    if (auto cp = (*s)->column_optional_int(2)) a.score_cp = static_cast<int>(*cp);
    if (auto mate = (*s)->column_optional_int(3)) a.mate = static_cast<int>(*mate);
    a.best_move = (*s)->column_text(4);
    a.pv = (*s)->column_text(5);
    return std::optional<AnalysisRecord>{std::move(a)};
    // STUB (void)fen; (void)min_depth;
    // STUB return not_implemented();
    // END SOLUTION
}

Result<std::vector<OutboxEvent>> SqliteRepository::pending_events(int limit) {
    auto s = statement(
        "SELECT id, topic, payload, attempts FROM outbox WHERE dispatched_at IS NULL ORDER BY id LIMIT ?");
    if (!s) return std::unexpected(s.error());
    ResetOnExit guard{*s};
    if (auto r = (*s)->bind_all(limit); !r) return std::unexpected(r.error());
    std::vector<OutboxEvent> events;
    while (true) {
        auto row = (*s)->step();
        if (!row) return std::unexpected(row.error());
        if (!*row) break;
        events.push_back({(*s)->column_int(0), (*s)->column_text(1), (*s)->column_text(2),
                          static_cast<int>((*s)->column_int(3))});
    }
    return events;
}

Result<void> SqliteRepository::mark_dispatched(std::int64_t event_id) {
    auto s = statement(
        "UPDATE outbox SET dispatched_at = strftime('%Y-%m-%dT%H:%M:%SZ', 'now'), attempts = attempts + 1 "
        "WHERE id = ?");
    if (!s) return std::unexpected(s.error());
    ResetOnExit guard{*s};
    if (auto r = (*s)->bind_all(event_id); !r) return r;
    if (auto r = (*s)->run(); !r) return r;
    if (db_.changes() == 0) return fail(ErrorCode::NotFound, std::format("no outbox event {}", event_id));
    return {};
}

Result<void> SqliteRepository::record_failed_attempt(std::int64_t event_id) {
    auto s = statement("UPDATE outbox SET attempts = attempts + 1 WHERE id = ?");
    if (!s) return std::unexpected(s.error());
    ResetOnExit guard{*s};
    if (auto r = (*s)->bind_all(event_id); !r) return r;
    return (*s)->run();
}

Result<StorageStats> SqliteRepository::stats() {
    StorageStats st;
    // One read transaction, so the numbers are consistent with each other.
    auto tx = Transaction::begin(db_, Transaction::Mode::Deferred);
    if (!tx) return std::unexpected(tx.error());
    const std::pair<std::int64_t*, std::string_view> queries[] = {
        {&st.games, "SELECT count(*) FROM games"},
        {&st.positions, "SELECT count(*) FROM positions"},
        {&st.distinct_positions, "SELECT count(DISTINCT fen) FROM positions"},
        {&st.analyses, "SELECT count(*) FROM analysis"},
        {&st.pending_events, "SELECT count(*) FROM outbox WHERE dispatched_at IS NULL"},
    };
    for (const auto& [target, sql] : queries) {
        auto n = db_.query_int(sql);
        if (!n) return std::unexpected(n.error());
        *target = *n;
    }
    auto version = schema_version(db_);
    if (!version) return std::unexpected(version.error());
    st.schema_version = *version;
    if (auto r = tx->commit(); !r) return std::unexpected(r.error());
    return st;
}

}  // namespace chess::storage

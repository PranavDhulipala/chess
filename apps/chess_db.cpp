// chess_db: the ChessCpp game database from the command line.
//
//   chess_db [--db FILE | --pg URL] <command> [arguments]
//
// Commands:
//   init                          create the database / migrate it to the latest schema
//   import [--white W] [--black B] [--event E] [--result R] [--fen FEN] MOVE...
//                                 store a game; moves in UCI or SAN ("e4 e5 Nf3" or "e2e4 e7e5")
//   import-fen FEN                store a single position (a game with no moves)
//   import-json FILE              import games from a chesscpp.games JSON file
//   export-json [FILE]            export every game (stdout if no FILE)
//   list [N]                      the newest N games (default 20)
//   show ID                       one game, with its moves
//   find FEN                      games that reached this position
//   analysis FEN [--depth N]      cached analysis for a position (depth >= N)
//   stats                         row counts, cache size, pending outbox events
//   dispatch                      publish pending outbox events to stdout
//   sql QUERY                     run a query and print the rows        (SQLite only; labs)
//   explain QUERY                 EXPLAIN QUERY PLAN for a query        (SQLite only; labs)
//   version
//
// The default database is chess.db in the current directory.

#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <chesscpp/version.hpp>

#include "core/position.hpp"
#include "storage/migrations.hpp"
#include "storage/outbox.hpp"
#include "storage/pg_repository.hpp"
#include "storage/sqlite_repository.hpp"
#ifdef CHESSCPP_HAS_JSON
#include "storage/json_io.hpp"
#endif

namespace {

using namespace chess::storage;

int usage() {
    std::cerr << "usage: chess_db [--db FILE | --pg URL] <command> [arguments]\n"
                 "commands: init, import, import-fen, import-json, export-json, list, show, find,\n"
                 "          analysis, stats, dispatch, sql, explain, version\n"
                 "(see the comment at the top of apps/chess_db.cpp for details)\n";
    return 2;
}

int report(const DbError& e) {
    std::cerr << "error: " << e.what() << '\n';
    return 1;
}

void print_game_line(const GameRecord& g) {
    std::cout << std::format("{:>6}  {:<20}  {:<16} - {:<16} {:<8} {:>3} plies\n", g.id, g.created_at,
                             g.white.empty() ? "?" : g.white, g.black.empty() ? "?" : g.black, g.result,
                             g.moves.size());
}

// Prints every row of a query, tab-separated, with a header line.
int run_sql(Database& db, const std::string& sql) {
    auto stmt = db.prepare(sql);
    if (!stmt) return report(stmt.error());
    for (int c = 0; c < stmt->column_count(); ++c) std::cout << (c ? "\t" : "") << stmt->column_name(c);
    std::cout << '\n';
    while (true) {
        auto row = stmt->step();
        if (!row) return report(row.error());
        if (!*row) break;
        for (int c = 0; c < stmt->column_count(); ++c)
            std::cout << (c ? "\t" : "") << (stmt->column_is_null(c) ? "NULL" : stmt->column_text(c));
        std::cout << '\n';
    }
    return 0;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    std::string db_path = "chess.db";
    std::string pg_url;
    while (args.size() >= 2 && (args[0] == "--db" || args[0] == "--pg")) {
        (args[0] == "--db" ? db_path : pg_url) = args[1];
        args.erase(args.begin(), args.begin() + 2);
    }
    if (args.empty()) return usage();
    const std::string command = args[0];
    args.erase(args.begin());

    if (command == "version") {
        std::cout << std::format("chess_db {} (schema v{}, postgres: {}, json: {})\n", chess::version::full,
                                 game_db_migrations().back().version, postgres_available() ? "yes" : "no",
#ifdef CHESSCPP_HAS_JSON
                                 "yes"
#else
                                 "no"
#endif
        );
        return 0;
    }

    // Open the backend. Raw SQL (sql/explain) needs the SQLite one.
    std::unique_ptr<GameRepository> repo;
    SqliteRepository* sqlite = nullptr;
    if (!pg_url.empty()) {
        auto r = open_postgres_repository(pg_url);
        if (!r) return report(r.error());
        repo = std::move(*r);
    } else {
        auto r = SqliteRepository::open(db_path);
        if (!r) return report(r.error());
        sqlite = r->get();
        repo = std::move(*r);
    }

    if (command == "init") {
        auto st = repo->stats();
        if (!st) return report(st.error());
        std::cout << std::format("database ready, schema version {}\n", st->schema_version);
        return 0;
    }

    if (command == "import" || command == "import-fen") {
        GameRecord game;
        std::vector<std::string> moves;
        if (command == "import-fen") {
            if (args.empty()) return usage();
            game.start_fen = args[0];
            for (std::size_t i = 1; i < args.size(); ++i) game.start_fen += " " + args[i];  // FEN may arrive split
        } else {
            for (std::size_t i = 0; i < args.size(); ++i) {
                const auto& a = args[i];
                const bool has_value = i + 1 < args.size();
                if (a == "--white" && has_value) game.white = args[++i];
                else if (a == "--black" && has_value) game.black = args[++i];
                else if (a == "--event" && has_value) game.event = args[++i];
                else if (a == "--result" && has_value) game.result = args[++i];
                else if (a == "--fen" && has_value) game.start_fen = args[++i];
                else {
                    for (auto& w : split_words(a)) moves.push_back(std::move(w));  // "e4 e5" in one argument works too
                }
            }
        }
        auto uci = normalize_moves(game.start_fen, moves);
        if (!uci) return report(uci.error());
        game.moves = std::move(*uci);
        auto id = repo->add_game(game);
        if (!id) return report(id.error());
        std::cout << std::format("stored game {} ({} plies)\n", *id, game.moves.size());
        return 0;
    }

    if (command == "import-json" || command == "export-json") {
#ifdef CHESSCPP_HAS_JSON
        if (command == "import-json") {
            if (args.empty()) return usage();
            auto games = import_games_json(read_file(args[0]));
            if (!games) return report(games.error());
            // SQLite: one outer transaction makes the import all-or-nothing, and
            // much faster (one commit instead of one per game; see the lab).
            // Each add_game's own transaction nests inside it as a SAVEPOINT.
            std::optional<Transaction> batch;
            if (sqlite) {
                auto tx = Transaction::begin(sqlite->database());
                if (!tx) return report(tx.error());
                batch.emplace(std::move(*tx));
            }
            for (const auto& g : *games) {
                auto id = repo->add_game(g);
                if (!id) return report(id.error());  // `batch` rolls everything back
            }
            if (batch) {
                if (auto r = batch->commit(); !r) return report(r.error());
            }
            std::cout << std::format("imported {} games\n", games->size());
            return 0;
        }
        std::vector<GameRecord> all;
        for (int offset = 0;; offset += 500) {  // page through: never load an unbounded result at once
            auto page = repo->list_games(500, offset);
            if (!page) return report(page.error());
            all.insert(all.end(), page->begin(), page->end());
            if (page->size() < 500) break;
        }
        const auto text = export_games_json(all);
        if (args.empty()) {
            std::cout << text << '\n';
        } else {
            std::ofstream(args[0], std::ios::binary) << text << '\n';
            std::cout << std::format("exported {} games to {}\n", all.size(), args[0]);
        }
        return 0;
#else
        std::cerr << "error: this build has no JSON support (nlohmann-json was not found)\n";
        return 1;
#endif
    }

    if (command == "list") {
        const int limit = args.empty() ? 20 : std::atoi(args[0].c_str());
        auto games = repo->list_games(limit);
        if (!games) return report(games.error());
        for (const auto& g : *games) print_game_line(g);
        return 0;
    }

    if (command == "show") {
        if (args.empty()) return usage();
        auto game = repo->get_game(std::atoll(args[0].c_str()));
        if (!game) return report(game.error());
        if (!*game) {
            std::cerr << "no such game\n";
            return 1;
        }
        const auto& g = **game;
        print_game_line(g);
        if (!g.event.empty()) std::cout << "event: " << g.event << '\n';
        std::cout << "start: " << g.start_fen << '\n' << "moves: " << join_words(g.moves) << '\n';
        return 0;
    }

    if (command == "find") {
        if (args.empty()) return usage();
        auto ids = repo->find_games_with_position(join_words(args));
        if (!ids) return report(ids.error());
        std::cout << std::format("{} game(s)", ids->size());
        for (auto id : *ids) std::cout << ' ' << id;
        std::cout << '\n';
        return 0;
    }

    if (command == "analysis") {
        if (args.empty()) return usage();
        // The FEN may be split over several arguments.
        int min_depth = 0;
        std::vector<std::string> words;
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (args[i] == "--depth" && i + 1 < args.size()) min_depth = std::atoi(args[++i].c_str());
            else words.push_back(args[i]);
        }
        auto a = repo->get_analysis(join_words(words), min_depth);
        if (!a) return report(a.error());
        if (!*a) {
            std::cout << "no cached analysis\n";
            return 0;
        }
        std::cout << std::format("depth {}  {}  best {}  pv {}\n", (*a)->depth,
                                 (*a)->mate ? std::format("mate {}", *(*a)->mate)
                                            : std::format("cp {}", (*a)->score_cp.value_or(0)),
                                 (*a)->best_move, (*a)->pv);
        return 0;
    }

    if (command == "stats") {
        auto st = repo->stats();
        if (!st) return report(st.error());
        std::cout << std::format(
            "schema version     {}\ngames              {}\npositions          {}\ndistinct positions {}\n"
            "cached analyses    {}\npending events     {}\n",
            st->schema_version, st->games, st->positions, st->distinct_positions, st->analyses, st->pending_events);
        return 0;
    }

    if (command == "dispatch") {
        // A stand-in for a message broker: "publishing" prints the event.
        OutboxDispatcher dispatcher(*repo, [](const OutboxEvent& e) {
            std::cout << std::format("{} #{} {}\n", e.topic, e.id, e.payload);
            return true;
        });
        auto n = dispatcher.dispatch_once();
        if (!n) return report(n.error());
        std::cout << std::format("dispatched {} event(s)\n", *n);
        return 0;
    }

    if (command == "sql" || command == "explain") {
        if (!sqlite) {
            std::cerr << "error: sql/explain work on SQLite databases only (use psql for PostgreSQL)\n";
            return 1;
        }
        if (args.empty()) return usage();
        const auto query = join_words(args);
        return run_sql(sqlite->database(), command == "explain" ? "EXPLAIN QUERY PLAN " + query : query);
    }

    return usage();
}

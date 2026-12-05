#pragma once
// The game database in the app (track 12 meets track 7), without Qt.
//
//   GamesController   lists, saves, loads, imports and exports games through
//                     storage::GameRepository (SQLite in the app's data folder)
//   GameAutosaver     a GameListener: saves every game the GameController
//                     finishes, once (a replayed game is not saved again)
//   CachingEngine     an IEngine decorator for the coach: answers from the
//                     analysis cache (storage::AnalysisCache) when it can, and
//                     stores what the real engine finds
//
// The Qt view (src/ui/games_panel.*) only shows a list and calls these.
// Everything here runs on the owner (UI) thread, except CachingEngine, whose
// callbacks run on engine threads: it has its own repository connection.

#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/game_controller.hpp"
#include "core/game.hpp"
#include "engine/engine.hpp"
#include "storage/analysis_cache.hpp"
#include "storage/repository.hpp"

namespace chess {

template <typename T>
using AppResult = std::expected<T, std::string>;

// "1-0", "0-1", "1/2-1/2" or "*".
std::string_view result_string(Outcome o);
Outcome outcome_from_result(std::string_view result);

class GamesController {
public:
    struct Summary {
        storage::GameId id = 0;
        std::string date;  // created_at, "YYYY-MM-DD HH:MM"
        std::string white;
        std::string black;
        std::string event;
        std::string result;
        std::size_t plies = 0;
    };
    struct Loaded {
        storage::GameRecord record;
        Game game;
        GameEnd end;  // outcome from the stored result; the ending is unknown (None)
    };

    // Opens (or creates and migrates) a SQLite database; ":memory:" for tests.
    static AppResult<std::unique_ptr<GamesController>> open(const std::string& path);
    explicit GamesController(std::unique_ptr<storage::GameRepository> repository);

    AppResult<std::vector<Summary>> list(int limit = 500, int offset = 0);
    AppResult<storage::GameId> save(const Game& game, const std::string& white, const std::string& black,
                                    std::string_view result, const std::string& event);
    AppResult<Loaded> load(storage::GameId id);

    // PGN (track 1): one game, every game, or import a file of games.
    AppResult<std::string> export_pgn(storage::GameId id);
    AppResult<std::string> export_all_pgn();
    // Imports every game in `text`; all or nothing is *not* promised: games
    // before a broken one stay imported. Returns how many were added.
    AppResult<int> import_pgn(std::string_view text);

    storage::GameRepository& repository() { return *repo_; }

private:
    std::unique_ptr<storage::GameRepository> repo_;
};

class GameAutosaver final : private GameListener {
public:
    GameAutosaver(GameController& game, GamesController& games);
    ~GameAutosaver() override;
    GameAutosaver(const GameAutosaver&) = delete;
    GameAutosaver& operator=(const GameAutosaver&) = delete;

    // Who plays the next game(s), for the stored record.
    void set_players(std::string white, std::string black, std::string event);
    void set_enabled(bool on) { enabled_ = on; }

    std::optional<storage::GameId> last_saved() const { return last_saved_; }
    const std::string& last_error() const { return error_; }
    std::function<void(storage::GameId)> on_saved;    // e.g. refresh the list
    std::function<void(const std::string&)> on_error;

private:
    void state_changed(GameState from, GameState to) override;

    GameController& game_;
    GamesController& games_;
    bool enabled_ = true;
    std::string white_ = "You", black_ = "Engine", event_ = "ChessCpp game";
    std::string last_key_;  // start + moves + result of the last saved game: never saved twice
    std::optional<storage::GameId> last_saved_;
    std::string error_;
};

class CachingEngine final : public IEngine {
public:
    // `cache` must outlive this engine (and its pending callbacks).
    CachingEngine(IEngine& inner, storage::AnalysisCache& cache, int min_depth = 1);

    // Single-line, full-strength standard-chess requests (the cache is keyed
    // by FEN, and an atomic FEN reads like a standard one) are answered from the cache if
    // possible (on the caller's thread, like an engine thread would); every
    // other request goes straight to the inner engine.
    void search_async(SearchRequest request, SearchCallback done) override;
    void stop() override { inner_.stop(); }
    void cancel_pending() override { inner_.cancel_pending(); }
    bool supports(Variant v) const override { return inner_.supports(v); }  // track 13

    struct Stats {
        std::size_t hits = 0;
        std::size_t misses = 0;
        std::size_t stored = 0;
    };
    Stats stats() const;

    static std::optional<SearchResult> to_result(const storage::AnalysisRecord& a);
    static std::optional<storage::AnalysisRecord> to_record(const std::string& fen, const SearchResult& r);

private:
    IEngine& inner_;
    storage::AnalysisCache& cache_;
    int min_depth_;
    struct Counters;
    std::shared_ptr<Counters> counters_;
};

}  // namespace chess

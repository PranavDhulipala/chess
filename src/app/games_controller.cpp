#include "app/games_controller.hpp"

#include <atomic>
#include <format>
#include <utility>

#include "core/notation.hpp"
#include "core/pgn.hpp"
#include "storage/sqlite_repository.hpp"

namespace chess {

namespace {

std::string db_error(const storage::DbError& e) { return e.what(); }

// The PGN date of an ISO 8601 timestamp: "2026-12-05T10:00:00Z" -> "2026.12.05".
std::string pgn_date(std::string_view created_at) {
    if (created_at.size() < 10) return "????.??.??";
    std::string d(created_at.substr(0, 10));
    for (char& c : d)
        if (c == '-') c = '.';
    return d;
}

AppResult<Game> replay(const storage::GameRecord& r) {
    auto start = Position::from_fen(r.start_fen);
    if (!start) return std::unexpected("game " + std::to_string(r.id) + ": bad start position: " + start.error());
    Game game(*start);
    for (const std::string& uci : r.moves) {
        const auto m = parse_uci(game.position(), uci);
        if (!m || !game.play(*m)) return std::unexpected("game " + std::to_string(r.id) + ": illegal move " + uci);
    }
    return game;
}

PgnGame to_pgn_game(const storage::GameRecord& r, const Game& game) {
    PgnGame pgn = to_pgn(game, {{"Event", r.event.empty() ? std::string("?") : r.event},
                                {"Site", "ChessCpp"},
                                {"Date", pgn_date(r.created_at)},
                                {"White", r.white.empty() ? std::string("?") : r.white},
                                {"Black", r.black.empty() ? std::string("?") : r.black}});
    pgn.result = r.result.empty() ? "*" : r.result;  // a resignation is not on the board
    return pgn;
}

}  // namespace

std::string_view result_string(Outcome o) {
    switch (o) {
        case Outcome::WhiteWins: return "1-0";
        case Outcome::BlackWins: return "0-1";
        case Outcome::Draw: return "1/2-1/2";
        case Outcome::Ongoing: break;
    }
    return "*";
}

Outcome outcome_from_result(std::string_view result) {
    if (result == "1-0") return Outcome::WhiteWins;
    if (result == "0-1") return Outcome::BlackWins;
    if (result == "1/2-1/2") return Outcome::Draw;
    return Outcome::Ongoing;
}

// ---------------------------------------------------------------------------
// GamesController
// ---------------------------------------------------------------------------

AppResult<std::unique_ptr<GamesController>> GamesController::open(const std::string& path) {
    auto repo = storage::SqliteRepository::open(path);
    if (!repo) return std::unexpected("cannot open the game database " + path + ": " + db_error(repo.error()));
    return std::make_unique<GamesController>(std::move(*repo));
}

GamesController::GamesController(std::unique_ptr<storage::GameRepository> repository) : repo_(std::move(repository)) {}

AppResult<std::vector<GamesController::Summary>> GamesController::list(int limit, int offset) {
    auto games = repo_->list_games(limit, offset);
    if (!games) return std::unexpected(db_error(games.error()));
    std::vector<Summary> out;
    out.reserve(games->size());
    for (const auto& g : *games) {
        std::string date = g.created_at.substr(0, std::min<std::size_t>(16, g.created_at.size()));
        if (date.size() > 10 && date[10] == 'T') date[10] = ' ';
        out.push_back({g.id, std::move(date), g.white, g.black, g.event, g.result, g.moves.size()});
    }
    return out;
}

AppResult<storage::GameId> GamesController::save(const Game& game, const std::string& white, const std::string& black,
                                                 std::string_view result, const std::string& event) {
    storage::GameRecord r;
    r.white = white;
    r.black = black;
    r.event = event;
    r.result = std::string(result);
    r.start_fen = game.start_position().fen();
    for (const Move& m : game.moves()) r.moves.push_back(to_uci(m));
    auto id = repo_->add_game(r);
    if (!id) return std::unexpected(db_error(id.error()));
    return *id;
}

AppResult<GamesController::Loaded> GamesController::load(storage::GameId id) {
    auto r = repo_->get_game(id);
    if (!r) return std::unexpected(db_error(r.error()));
    if (!*r) return std::unexpected("no game " + std::to_string(id));
    auto game = replay(**r);
    if (!game) return std::unexpected(game.error());
    GameEnd end{outcome_from_result((*r)->result), Ending::None};
    return Loaded{std::move(**r), std::move(*game), end};
}

AppResult<std::string> GamesController::export_pgn(storage::GameId id) {
    auto loaded = load(id);
    if (!loaded) return std::unexpected(loaded.error());
    return write_pgn(to_pgn_game(loaded->record, loaded->game));
}

AppResult<std::string> GamesController::export_all_pgn() {
    std::string out;
    for (int offset = 0;; offset += 200) {
        auto page = repo_->list_games(200, offset);
        if (!page) return std::unexpected(db_error(page.error()));
        if (page->empty()) break;
        for (const auto& r : *page) {
            auto game = replay(r);
            if (!game) return std::unexpected(game.error());
            if (!out.empty()) out += '\n';
            out += write_pgn(to_pgn_game(r, *game));
        }
    }
    return out;
}

AppResult<int> GamesController::import_pgn(std::string_view text) {
    auto games = read_pgn_games(text);
    if (!games) return std::unexpected("PGN " + to_string(games.error()));
    int added = 0;
    for (const PgnGame& pgn : *games) {
        storage::GameRecord r;
        r.white = std::string(pgn.tag("White").value_or("?"));
        r.black = std::string(pgn.tag("Black").value_or("?"));
        r.event = std::string(pgn.tag("Event").value_or(""));
        r.result = pgn.result;
        r.start_fen = pgn.start.fen();
        for (const PgnMove& m : pgn.moves) r.moves.push_back(to_uci(m.move));
        auto id = repo_->add_game(r);
        if (!id) return std::unexpected(std::format("game {} of the file: {}", added + 1, db_error(id.error())));
        ++added;
    }
    return added;
}

// ---------------------------------------------------------------------------
// GameAutosaver
// ---------------------------------------------------------------------------

GameAutosaver::GameAutosaver(GameController& game, GamesController& games) : game_(game), games_(games) {
    game_.add_listener(this);
}

GameAutosaver::~GameAutosaver() { game_.remove_listener(this); }

void GameAutosaver::set_players(std::string white, std::string black, std::string event) {
    white_ = std::move(white);
    black_ = std::move(black);
    event_ = std::move(event);
}

void GameAutosaver::state_changed(GameState, GameState to) {
    if (to != GameState::GameOver || !enabled_ || game_.reviewing()) return;
    const Game& g = game_.game();
    if (g.moves().empty()) return;  // resigned before the first move: nothing worth keeping
    const std::string_view result = result_string(game_.end().outcome);
    std::string key = g.start_position().fen();
    for (const Move& m : g.moves()) key += ' ' + to_uci(m);
    key += ' ';
    key += result;
    if (key == last_key_) return;  // the same game again (undo, then the same ending)
    auto id = games_.save(g, white_, black_, result, event_);
    if (!id) {
        error_ = id.error();
        if (on_error) on_error(error_);
        return;
    }
    last_key_ = std::move(key);
    last_saved_ = *id;
    error_.clear();
    if (on_saved) on_saved(*id);
}

// ---------------------------------------------------------------------------
// CachingEngine
// ---------------------------------------------------------------------------

struct CachingEngine::Counters {
    std::atomic<std::size_t> hits{0};
    std::atomic<std::size_t> misses{0};
    std::atomic<std::size_t> stored{0};
};

CachingEngine::CachingEngine(IEngine& inner, storage::AnalysisCache& cache, int min_depth)
    : inner_(inner), cache_(cache), min_depth_(min_depth), counters_(std::make_shared<Counters>()) {}

CachingEngine::Stats CachingEngine::stats() const {
    return {counters_->hits.load(), counters_->misses.load(), counters_->stored.load()};
}

std::optional<SearchResult> CachingEngine::to_result(const storage::AnalysisRecord& a) {
    if (a.best_move.empty() || (!a.score_cp && !a.mate)) return std::nullopt;
    SearchResult r;
    r.bestmove = a.best_move;
    InfoLine line;
    line.depth = a.depth;
    line.score = a.mate ? Score::mate(*a.mate) : Score::cp(*a.score_cp);
    line.pv = storage::split_words(a.pv);
    if (line.pv.empty()) line.pv.push_back(a.best_move);
    r.lines.push_back(std::move(line));
    return r;
}

std::optional<storage::AnalysisRecord> CachingEngine::to_record(const std::string& fen, const SearchResult& r) {
    if (r.bestmove.empty() || r.lines.empty()) return std::nullopt;
    const InfoLine& line = r.lines.front();
    storage::AnalysisRecord a;
    a.fen = fen;
    a.depth = line.depth;
    if (line.score.is_mate()) a.mate = line.score.value;
    else a.score_cp = line.score.value;
    a.best_move = r.bestmove;
    a.pv = storage::join_words(line.pv);
    return a;
}

void CachingEngine::search_async(SearchRequest request, SearchCallback done) {
    const bool cacheable = request.variant == Variant::Standard && request.multipv == 1 && request.strength.skill_level >= 20 && !request.strength.elo;
    if (!cacheable) return inner_.search_async(std::move(request), std::move(done));
    if (auto hit = cache_.get(request.fen, min_depth_); hit && *hit) {
        if (auto r = to_result(**hit)) {
            counters_->hits.fetch_add(1, std::memory_order_relaxed);
            done(std::move(*r));
            return;
        }
    }
    counters_->misses.fetch_add(1, std::memory_order_relaxed);
    // The callback runs on an engine thread: the cache is thread-safe, and
    // `counters_` is shared so it outlives this object if a late reply comes.
    std::string fen = request.fen;  // copied first: `request` is moved below
    inner_.search_async(std::move(request), [fen = std::move(fen), &cache = cache_, counters = counters_,
                                             done = std::move(done)](SearchOutcome outcome) {
        if (outcome) {
            if (auto record = to_record(fen, *outcome); record && record->depth > 0 && cache.put(*record))
                counters->stored.fetch_add(1, std::memory_order_relaxed);
        }
        done(std::move(outcome));
    });
}

}  // namespace chess

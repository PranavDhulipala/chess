// The game database in the app (track 7 meets track 12 and track 1's PGN):
// GamesController, GameAutosaver and the coach's CachingEngine, on an
// in-memory SQLite database.

#include <gtest/gtest.h>

#include "app/games_controller.hpp"
#include "app_test_support.hpp"
#include "core/notation.hpp"
#include "storage/sqlite_repository.hpp"

namespace {

using namespace chess;
using namespace chess::testing;

std::unique_ptr<GamesController> open_memory() {
    auto games = GamesController::open(":memory:");
    EXPECT_TRUE(games.has_value()) << (games ? "" : games.error());
    return games ? std::move(*games) : nullptr;
}

Game game_of(std::initializer_list<std::string_view> moves) {
    Game g;
    for (auto uci : moves) EXPECT_TRUE(g.play_uci(uci)) << uci;
    return g;
}

TEST(ResultStrings, RoundTrip) {
    for (Outcome o : {Outcome::WhiteWins, Outcome::BlackWins, Outcome::Draw, Outcome::Ongoing})
        EXPECT_EQ(outcome_from_result(result_string(o)), o);
    EXPECT_EQ(result_string(Outcome::Draw), "1/2-1/2");
    EXPECT_EQ(outcome_from_result("garbage"), Outcome::Ongoing);
}

TEST(GamesController, SavesListsAndLoadsGames) {
    auto games = open_memory();
    ASSERT_TRUE(games);
    const Game g = game_of({"f2f3", "e7e5", "g2g4", "d8h4"});
    auto id = games->save(g, "You", "Stockfish", "0-1", "Casual game");
    ASSERT_TRUE(id.has_value()) << id.error();

    auto list = games->list();
    ASSERT_TRUE(list.has_value()) << list.error();
    ASSERT_EQ(list->size(), 1u);
    EXPECT_EQ((*list)[0].id, *id);
    EXPECT_EQ((*list)[0].white, "You");
    EXPECT_EQ((*list)[0].black, "Stockfish");
    EXPECT_EQ((*list)[0].result, "0-1");
    EXPECT_EQ((*list)[0].plies, 4u);

    auto loaded = games->load(*id);
    ASSERT_TRUE(loaded.has_value()) << loaded.error();
    EXPECT_EQ(loaded->game.moves().size(), 4u);
    EXPECT_EQ(loaded->game.position().fen(), g.position().fen());
    EXPECT_EQ(loaded->end.outcome, Outcome::BlackWins);
    EXPECT_FALSE(games->load(*id + 100).has_value());
}

TEST(GamesController, ExportsAndImportsPgn) {
    auto games = open_memory();
    ASSERT_TRUE(games);
    ASSERT_TRUE(games->save(game_of({"e2e4", "e7e5", "g1f3"}), "Alice", "Bob", "*", "Club").has_value());
    ASSERT_TRUE(games->save(game_of({"d2d4", "d7d5"}), "Carol", "Dan", "1/2-1/2", "Club").has_value());

    auto pgn = games->export_all_pgn();
    ASSERT_TRUE(pgn.has_value()) << pgn.error();
    EXPECT_NE(pgn->find("[White \"Alice\"]"), std::string::npos) << *pgn;
    EXPECT_NE(pgn->find("1. e4 e5 2. Nf3"), std::string::npos) << *pgn;
    EXPECT_NE(pgn->find("1/2-1/2"), std::string::npos);

    auto other = open_memory();
    ASSERT_TRUE(other);
    auto added = other->import_pgn(*pgn);
    ASSERT_TRUE(added.has_value()) << added.error();
    EXPECT_EQ(*added, 2);
    auto list = other->list();
    ASSERT_TRUE(list.has_value());
    ASSERT_EQ(list->size(), 2u);
    // Round trip: exporting the imported games gives the same moves and players.
    auto again = other->export_all_pgn();
    ASSERT_TRUE(again.has_value());
    EXPECT_NE(again->find("[Black \"Dan\"]"), std::string::npos);
    EXPECT_NE(again->find("1. d4 d5"), std::string::npos);

    EXPECT_FALSE(other->import_pgn("1. e4 Ke3 *").has_value()) << "an illegal move is an error";
}

TEST(GamesController, ExportsOneGame) {
    auto games = open_memory();
    ASSERT_TRUE(games);
    auto id = games->save(game_of({"e2e4"}), "A", "B", "*", "E");
    ASSERT_TRUE(id.has_value());
    auto pgn = games->export_pgn(*id);
    ASSERT_TRUE(pgn.has_value()) << pgn.error();
    EXPECT_NE(pgn->find("1. e4"), std::string::npos);
}

struct AutosaveFixture : ::testing::Test {
    ManualEngine player, coach;
    ManualExecutor executor;
    ManualClock time;
    GameController gc{player, coach, executor, time};
    std::unique_ptr<GamesController> games = open_memory();
    GameAutosaver saver{gc, *games};

    Move m(std::string_view uci) { return *parse_uci(gc.game().position(), uci); }
    std::size_t stored() { return games->list()->size(); }
};

TEST_F(AutosaveFixture, SavesAFinishedGameOnce) {
    std::vector<storage::GameId> saved;
    saver.on_saved = [&](storage::GameId id) { saved.push_back(id); };
    saver.set_players("You", "Own engine", "Casual game");
    gc.new_game(Position::start(), Color::White);
    gc.play(m("e2e4"));
    player.reply("e7e5");
    executor.drain();
    gc.resign();
    ASSERT_EQ(gc.state(), GameState::GameOver);
    ASSERT_EQ(saved.size(), 1u) << saver.last_error();
    auto list = games->list();
    ASSERT_EQ(list->size(), 1u);
    EXPECT_EQ((*list)[0].black, "Own engine");
    EXPECT_EQ((*list)[0].result, "0-1");
    EXPECT_EQ((*list)[0].plies, 2u);

    // Replaying it from the Games panel does not store it again.
    auto loaded = games->load(saved[0]);
    ASSERT_TRUE(loaded.has_value());
    gc.review(loaded->game, Color::White, loaded->end);
    EXPECT_EQ(gc.state(), GameState::GameOver);
    EXPECT_EQ(stored(), 1u);
}

TEST_F(AutosaveFixture, SkipsEmptyGamesAndCanBeDisabled) {
    gc.new_game(Position::start(), Color::White);
    gc.resign();  // no moves: nothing worth keeping
    EXPECT_EQ(stored(), 0u);

    saver.set_enabled(false);
    gc.new_game(Position::start(), Color::White);
    gc.play(m("d2d4"));
    gc.resign();
    EXPECT_EQ(stored(), 0u);
}

// --- CachingEngine ---------------------------------------------------------------

struct CacheFixture : ::testing::Test {
    std::unique_ptr<storage::SqliteRepository> repo = *storage::SqliteRepository::open(":memory:");
    storage::AnalysisCache cache{*repo, 64};
    ManualEngine inner;
    CachingEngine engine{inner, cache};
    std::vector<SearchOutcome> results;

    void ask(const std::string& fen, Strength strength = Strength::full(), int multipv = 1) {
        engine.search_async({.fen = fen, .movetime = Millis(100), .multipv = multipv, .strength = strength},
                            [this](SearchOutcome o) { results.push_back(std::move(o)); });
    }
};

TEST_F(CacheFixture, AMissGoesToTheEngineAndTheAnswerIsStored) {
    const std::string fen = Position::start().fen();
    ask(fen);
    ASSERT_EQ(inner.pending(), 1u);
    inner.reply("e2e4", Score::cp(30));
    ASSERT_EQ(results.size(), 1u);
    EXPECT_EQ(engine.stats().misses, 1u);
    EXPECT_EQ(engine.stats().stored, 1u);

    ask(fen);  // now from the cache, at once
    EXPECT_EQ(inner.pending(), 0u);
    ASSERT_EQ(results.size(), 2u);
    ASSERT_TRUE(results[1].has_value());
    EXPECT_EQ(results[1]->bestmove, "e2e4");
    ASSERT_FALSE(results[1]->lines.empty());
    EXPECT_EQ(results[1]->lines[0].score, Score::cp(30));
    EXPECT_EQ(engine.stats().hits, 1u);
}

TEST_F(CacheFixture, WeakenedOrMultiLineSearchesBypassTheCache) {
    const std::string fen = Position::start().fen();
    ask(fen);
    inner.reply("e2e4");
    ask(fen, Strength::skill(3));  // the opponent at a level: never from the cache
    ask(fen, Strength::full(), 3);
    EXPECT_EQ(inner.pending(), 2u);
    EXPECT_EQ(engine.stats().hits, 0u);
}

TEST_F(CacheFixture, MateScoresRoundTrip) {
    SearchResult r;
    r.bestmove = "d8h4";
    r.lines.push_back({.depth = 5, .multipv = 1, .score = Score::mate(1), .pv = {"d8h4"}});
    auto record = CachingEngine::to_record("fen", r);
    ASSERT_TRUE(record.has_value());
    auto back = CachingEngine::to_result(*record);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->lines[0].score, Score::mate(1));
    EXPECT_EQ(back->lines[0].pv, std::vector<std::string>{"d8h4"});
}

}  // namespace

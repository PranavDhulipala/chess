// Track 13, part 2: the app logic behind the new screens. The New game
// options and plan_game, the handicap editor's model, crazyhouse drops and
// Chess960 clicks, the practice screen's progress and grouping, the puzzle
// run's streak, the VariantRouter, and variant games in the GameController.
// No Qt, no real engine: ManualEngine, ManualExecutor, ManualClock.

#include <gtest/gtest.h>

#include <map>
#include <random>
#include <set>

#include "app/board_input.hpp"
#include "app/game_controller.hpp"
#include "app/new_game.hpp"
#include "app/practice_view.hpp"
#include "app/switchable_engine.hpp"
#include "app/variant_router.hpp"
#include "app_test_support.hpp"
#include "core/notation.hpp"

using namespace chess;
using namespace std::chrono_literals;
using chess::testing::ManualEngine;
using chess::testing::ManualExecutor;

namespace {

Square sq(std::string_view name) { return *parse_square(name); }

Position fen(std::string_view f, Variant v = Variant::Standard) {
    auto p = Position::from_fen(f, v);
    EXPECT_TRUE(p) << f << ": " << (p ? "" : p.error());
    return p ? *p : Position::start();
}

class MapStore final : public SettingsStore {
public:
    std::optional<std::string> get(std::string_view key) const override {
        const auto it = values.find(std::string(key));
        return it == values.end() ? std::nullopt : std::optional(it->second);
    }
    void set(std::string_view key, const std::string& value) override { values[std::string(key)] = value; }
    std::map<std::string, std::string> values;
};

// An engine that plays only the variants it is told, and counts searches.
class PickyEngine final : public IEngine {
public:
    explicit PickyEngine(std::set<Variant> plays) : plays_(std::move(plays)) {}
    void search_async(SearchRequest request, SearchCallback done) override {
        requests.push_back(request.variant);
        SearchResult r;
        r.bestmove = "e2e4";
        done(std::move(r));
    }
    void stop() override {}
    void cancel_pending() override { ++cancels; }
    bool supports(Variant v) const override { return plays_.contains(v); }
    std::vector<Variant> requests;
    int cancels = 0;

private:
    std::set<Variant> plays_;
};

}  // namespace

// --- choosing the engine -------------------------------------------------------

TEST(ChooseEngine, KeepsStockfishWhereItPlays) {
    for (const Variant v : {Variant::Standard, Variant::Chess960}) {
        const EngineChoice c = choose_engine(v, EngineKind::Stockfish, true);
        EXPECT_EQ(c.engine, EngineKind::Stockfish) << variant_name(v);
        EXPECT_TRUE(c.note.empty());
    }
}

TEST(ChooseEngine, FallsBackToOurEngineAndSaysWhy) {
    for (const Variant v : {Variant::KingOfTheHill, Variant::ThreeCheck, Variant::Atomic, Variant::Crazyhouse}) {
        const EngineChoice c = choose_engine(v, EngineKind::Stockfish, true);
        EXPECT_EQ(c.engine, EngineKind::Own) << variant_name(v);
        EXPECT_NE(c.note.find(variant_name(v)), std::string::npos) << c.note;
    }
    const EngineChoice missing = choose_engine(Variant::Standard, EngineKind::Stockfish, false);
    EXPECT_EQ(missing.engine, EngineKind::Own);
    EXPECT_NE(missing.note.find("not found"), std::string::npos);
}

TEST(ChooseEngine, OurEngineIsNeverSwitched) {
    for (const Variant v : AllVariants) {
        const EngineChoice c = choose_engine(v, EngineKind::Own, true);
        EXPECT_EQ(c.engine, EngineKind::Own);
        EXPECT_TRUE(c.note.empty());
    }
}

// --- the handicap editor ---------------------------------------------------------

TEST(HandicapDraft, PresetTakesTheGiversPieces) {
    HandicapDraft d(Color::Black);
    d.set_preset(Handicap::TwoPieces);
    EXPECT_EQ(d.removed(), (std::vector<Square>{sq("b8"), sq("g8")}));
    EXPECT_EQ(d.removed_white(), (std::vector<Square>{sq("b1"), sq("g1")}));
    EXPECT_EQ(d.preset(), Handicap::TwoPieces);
    EXPECT_FALSE(d.custom());
    EXPECT_EQ(d.describe(), "Two knights odds");
    const auto board = d.board();
    EXPECT_TRUE(board[static_cast<std::size_t>(sq("b8"))].empty());
    EXPECT_FALSE(board[static_cast<std::size_t>(sq("b1"))].empty());
}

TEST(HandicapDraft, ClickingPiecesOffMatchesAPreset) {
    HandicapDraft d(Color::White);
    EXPECT_TRUE(d.toggle(sq("b1")));
    EXPECT_EQ(d.preset(), Handicap::Knight);
    EXPECT_TRUE(d.toggle(sq("g1")));
    EXPECT_EQ(d.preset(), Handicap::TwoPieces);  // in any order
    EXPECT_TRUE(d.toggle(sq("b1")));             // back on the board
    EXPECT_TRUE(d.custom());
    EXPECT_EQ(d.describe(), "Custom: g1 removed");
    EXPECT_TRUE(d.toggle(sq("g1")));
    EXPECT_TRUE(d.empty());
    EXPECT_EQ(d.describe(), "No handicap");
}

TEST(HandicapDraft, OnlyTheGiversPiecesButNotItsKing) {
    HandicapDraft d(Color::Black);
    EXPECT_FALSE(d.toggle(sq("e8")));  // the king
    EXPECT_FALSE(d.toggle(sq("b1")));  // the receiver's knight
    EXPECT_FALSE(d.toggle(sq("e4")));  // an empty square
    EXPECT_FALSE(d.toggle(64));
    EXPECT_TRUE(d.toggle(sq("a7")));
    EXPECT_EQ(d.removed_white(), std::vector<Square>{sq("a2")});
}

TEST(HandicapDraft, BuildsCustomAndPresetPositions) {
    HandicapDraft d(Color::Black);
    d.toggle(sq("d8"));
    d.toggle(sq("h8"));
    const auto custom = d.build();
    ASSERT_TRUE(custom) << custom.error();
    EXPECT_EQ(custom->fen(), "rnb1kbn1/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQq - 0 1");

    d.set_preset(Handicap::PawnAndMove);
    const auto pawn = d.build();
    ASSERT_TRUE(pawn) << pawn.error();
    EXPECT_EQ(pawn->side_to_move(), Color::White);  // Black gives the odds: White, the receiver, starts anyway
    HandicapDraft w(Color::White);
    w.set_preset(Handicap::PawnAndMove);
    EXPECT_EQ(w.build()->side_to_move(), Color::Black);  // and here the receiver is Black: it moves first
}

// --- the New game options -------------------------------------------------------

TEST(NewGameOptions, RoundTripThroughTheSettings) {
    MapStore store;
    NewGameOptions o;
    o.variant = Variant::Chess960;
    o.chess960_position = 42;
    o.side = Side::Random;
    o.time = TimeControl{3min, 2s};
    o.engine = EngineKind::Own;
    o.level = 9;
    o.handicap_squares = {sq("b1"), sq("a2")};
    o.save(store);
    const NewGameOptions back = NewGameOptions::load(store);
    EXPECT_EQ(back.variant, Variant::Chess960);
    EXPECT_EQ(back.chess960_position, 42);
    EXPECT_EQ(back.side, Side::Random);
    ASSERT_TRUE(back.time);
    EXPECT_EQ(back.time->base, 3min);
    EXPECT_EQ(back.time->increment, 2s);
    EXPECT_EQ(back.engine, EngineKind::Own);
    EXPECT_EQ(back.level, 9);
    EXPECT_EQ(back.handicap_squares, (std::vector<Square>{sq("b1"), sq("a2")}));
}

TEST(NewGameOptions, UntimedAndPresetsRoundTrip) {
    MapStore store;
    NewGameOptions o;
    o.handicap = Handicap::Rook;
    o.save(store);
    const NewGameOptions back = NewGameOptions::load(store);
    EXPECT_FALSE(back.time);
    EXPECT_EQ(back.handicap, Handicap::Rook);
    EXPECT_TRUE(back.handicap_squares.empty());
}

TEST(NewGameOptions, BrokenValuesFallBackToDefaults) {
    MapStore store;
    store.values = {{"newgame/variant", "shogi"}, {"newgame/chess960", "5000"}, {"newgame/level", "99"},
                    {"newgame/time", "fast"},     {"newgame/side", "?"},        {"newgame/handicap", "bishop"}};
    const NewGameOptions o = NewGameOptions::load(store);
    const NewGameOptions d;
    EXPECT_EQ(o.variant, d.variant);
    EXPECT_EQ(o.chess960_position, d.chess960_position);
    EXPECT_EQ(o.level, d.level);
    EXPECT_FALSE(o.time);
    EXPECT_EQ(o.side, Side::White);
    EXPECT_EQ(o.handicap, Handicap::None);
}

TEST(NewGameOptions, FirstRunTakesTheOldPlayTabSettings) {
    MapStore store;
    store.values = {{"play/level", "6"}, {"play/color", "1"}, {"play/opponent", "own"}, {"play/time_control", "2"}};
    const NewGameOptions o = NewGameOptions::load(store);
    EXPECT_EQ(o.level, 7);  // the old index is 0-based
    EXPECT_EQ(o.side, Side::Black);
    EXPECT_EQ(o.engine, EngineKind::Own);
    ASSERT_TRUE(o.time);
    EXPECT_EQ(*o.time, time_control_options()[2].tc);
}

// --- plan_game ---------------------------------------------------------------------

TEST(PlanGame, CrazyhouseAsBlackWithOurEngine) {
    std::mt19937 rng(1);
    NewGameOptions o;
    o.variant = Variant::Crazyhouse;
    o.side = Side::Black;
    o.time = TimeControl{5min, 0s};
    const auto s = plan_game(o, true, rng);
    ASSERT_TRUE(s) << s.error();
    EXPECT_EQ(s->me, Color::Black);
    EXPECT_EQ(s->start.variant(), Variant::Crazyhouse);
    EXPECT_EQ(s->start.side_to_move(), Color::White);  // the engine moves first
    EXPECT_EQ(s->engine, EngineKind::Own);
    EXPECT_FALSE(s->engine_note.empty());
    EXPECT_EQ(s->mode.kind, ModeKind::Variant);
    EXPECT_TRUE(s->mode.uses_clock());
    EXPECT_NE(s->description.find("Crazyhouse"), std::string::npos) << s->description;
    EXPECT_NE(s->description.find("Blitz 5+0"), std::string::npos) << s->description;
}

TEST(PlanGame, Chess960ByNumberOrAtRandom) {
    std::mt19937 rng(7);
    NewGameOptions o;
    o.variant = Variant::Chess960;
    o.chess960_position = 0;
    const auto chosen = plan_game(o, true, rng);
    ASSERT_TRUE(chosen) << chosen.error();
    EXPECT_EQ(chosen->start.fen(), Position::chess960_start(0).fen());
    EXPECT_EQ(chosen->engine, EngineKind::Stockfish);

    o.chess960_position = -1;
    std::set<std::string> seen;
    for (int i = 0; i < 10; ++i) {
        const auto r = plan_game(o, true, rng);
        ASSERT_TRUE(r);
        EXPECT_EQ(r->start.variant(), Variant::Chess960);
        seen.insert(r->start.fen());
    }
    EXPECT_GT(seen.size(), 5u);

    o.chess960_position = 960;
    EXPECT_FALSE(plan_game(o, true, rng));
}

TEST(PlanGame, RandomSideGivesBothColours) {
    std::mt19937 rng(3);
    NewGameOptions o;
    o.side = Side::Random;
    std::set<Color> sides;
    for (int i = 0; i < 20; ++i) {
        const auto s = plan_game(o, true, rng);
        ASSERT_TRUE(s);
        sides.insert(s->me);
        EXPECT_NE(s->description.find("you got"), std::string::npos);
    }
    EXPECT_EQ(sides.size(), 2u);
}

TEST(PlanGame, TheComputerGivesTheHandicap) {
    std::mt19937 rng(1);
    NewGameOptions o;
    o.handicap = Handicap::Knight;
    o.side = Side::White;
    auto s = plan_game(o, true, rng);
    ASSERT_TRUE(s) << s.error();
    EXPECT_EQ(s->mode.kind, ModeKind::Handicap);
    EXPECT_TRUE(s->start.at(sq("b8")).empty());  // the engine plays Black
    EXPECT_FALSE(s->start.at(sq("b1")).empty());

    o.side = Side::Black;
    s = plan_game(o, true, rng);
    ASSERT_TRUE(s);
    EXPECT_TRUE(s->start.at(sq("b1")).empty());  // now the engine is White
    EXPECT_FALSE(s->start.at(sq("b8")).empty());
}

TEST(PlanGame, CustomHandicapIsMirroredForTheGiver) {
    std::mt19937 rng(1);
    NewGameOptions o;
    o.handicap_squares = {sq("a1"), sq("h2")};
    const auto s = plan_game(o, true, rng);
    ASSERT_TRUE(s) << s.error();
    EXPECT_TRUE(s->start.at(sq("a8")).empty());
    EXPECT_TRUE(s->start.at(sq("h7")).empty());
    EXPECT_EQ(s->start.castling_rights() & BlackQueenSide, 0);  // its rook is gone
    EXPECT_NE(s->description.find("Custom"), std::string::npos) << s->description;
}

TEST(PlanGame, RejectsWhatCannotBePlayed) {
    std::mt19937 rng(1);
    NewGameOptions o;
    o.variant = Variant::Atomic;
    o.handicap = Handicap::Queen;
    EXPECT_FALSE(plan_game(o, true, rng));  // handicaps are standard chess
    o = {};
    o.level = 0;
    EXPECT_FALSE(plan_game(o, true, rng));
}

// --- crazyhouse drops and 960 clicks ----------------------------------------------

TEST(BoardInput, PocketSlotsInOrder) {
    const Position p = fen("2k5/8/8/8/8/8/8/4K3[QNNpp] w - - 0 1", Variant::Crazyhouse);
    EXPECT_EQ(pocket_slots(p, Color::White),
              (std::vector<PocketSlot>{{PieceType::Queen, 1}, {PieceType::Rook, 0}, {PieceType::Bishop, 0}, {PieceType::Knight, 2}, {PieceType::Pawn, 0}}));
    EXPECT_EQ(pocket_slots(p, Color::Black).back(), (PocketSlot{PieceType::Pawn, 2}));
    EXPECT_TRUE(pocket_slots(Position::start(), Color::White).empty());
}

TEST(BoardInput, PawnDropsAvoidTheBackRanks) {
    const Position p = fen("2k5/8/8/8/8/8/8/4K3[P] w - - 0 1", Variant::Crazyhouse);
    const auto targets = drop_targets(p, PieceType::Pawn);
    EXPECT_EQ(targets.size(), 48u);  // ranks 2..7 are all empty
    for (const Square s : targets) EXPECT_TRUE(rank_of(s) >= 1 && rank_of(s) <= 6) << square_name(s);
    EXPECT_TRUE(drop_targets(p, PieceType::Knight).empty());  // none in the pocket
    EXPECT_TRUE(drop_move(p, PieceType::Pawn, sq("e4")));
    EXPECT_FALSE(drop_move(p, PieceType::Pawn, sq("e8")));
    EXPECT_FALSE(drop_move(p, PieceType::Pawn, sq("e1")));  // occupied (and the first rank)
}

TEST(BoardInput, DropsMustAnswerCheck) {
    // The white king on e1 is checked by the rook on e8: only drops on e2..e7 block it.
    const Position p = fen("2k1r3/8/8/8/8/8/8/4K3[N] w - - 0 1", Variant::Crazyhouse);
    const auto targets = drop_targets(p, PieceType::Knight);
    EXPECT_EQ(targets.size(), 6u);
    for (const Square s : targets) EXPECT_EQ(file_of(s), 4) << square_name(s);
}

TEST(BoardInput, DropMateFromTheScenario) {
    const Position p = fen("6k1/5ppp/8/8/8/8/5PPP/6K1[R] w - - 0 1", Variant::Crazyhouse);
    const auto m = drop_move(p, PieceType::Rook, sq("a8"));
    ASSERT_TRUE(m);
    const Position after = p.after(*m);
    EXPECT_TRUE(after.in_check());
    EXPECT_TRUE(after.legal_moves().empty());
}

TEST(BoardInput, PromotionGivesFourMoves) {
    const Position p = fen("8/4P1k1/8/8/8/8/8/4K3 w - - 0 1");
    EXPECT_EQ(moves_between(p, sq("e7"), sq("e8")).size(), 4u);
    EXPECT_TRUE(moves_between(p, sq("e7"), sq("e6")).empty());
}

TEST(BoardInput, StandardCastlingIsTheKingsTwoSquareMove) {
    const Position p = fen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1");
    const auto m = moves_between(p, sq("e1"), sq("g1"));
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].flag, MoveFlag::CastleKing);
    EXPECT_EQ(king_destination(m[0]), sq("g1"));
}

TEST(BoardInput, Chess960CastlesByRookOrByTarget) {
    // King b1, rooks a1 and h1: queenside castling puts the king on c1 and the rook on d1.
    const Position p = fen("4k3/8/8/8/8/8/8/RK5R w KQ - 0 1", Variant::Chess960);
    const auto by_rook = moves_between(p, sq("b1"), sq("a1"));
    ASSERT_EQ(by_rook.size(), 1u);
    EXPECT_EQ(by_rook[0].flag, MoveFlag::CastleQueen);
    // c1 is also a plain king move: the plain move wins.
    const auto c1 = moves_between(p, sq("b1"), sq("c1"));
    ASSERT_EQ(c1.size(), 1u);
    EXPECT_EQ(c1[0].flag, MoveFlag::Normal);
    // g1: only castling gets the king there.
    const auto g1 = moves_between(p, sq("b1"), sq("g1"));
    ASSERT_EQ(g1.size(), 1u);
    EXPECT_EQ(g1[0].flag, MoveFlag::CastleKing);
    EXPECT_EQ(g1[0].to, sq("h1"));
}

TEST(BoardInput, ThreeCheckCounter) {
    const Position p = fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1 +2+0", Variant::ThreeCheck);
    EXPECT_EQ(checks_text(p, Color::White), "Checks: 2 of 3");
    EXPECT_EQ(checks_text(p, Color::Black), "Checks: 0 of 3");
    EXPECT_TRUE(checks_text(Position::start(), Color::White).empty());
}

// --- the practice screen ------------------------------------------------------------

TEST(PracticeView, GroupsInTeachingOrder) {
    std::vector<Scenario> s(5);
    s[0].category = "Opening traps";
    s[1].category = "Basic mates";
    s[2].category = "Something new";
    s[3].category = "Opening traps";
    s[4].category = "Trap a piece";
    const auto g = group_scenarios(s);
    ASSERT_EQ(g.size(), 4u);
    EXPECT_EQ(g[0].category, "Basic mates");
    EXPECT_EQ(g[1].category, "Trap a piece");
    EXPECT_EQ(g[2].category, "Opening traps");
    EXPECT_EQ(g[2].indices, (std::vector<std::size_t>{0, 3}));
    EXPECT_EQ(g[3].category, "Something new");
}

TEST(PracticeView, MoveLimitOfCombinedGoals) {
    EXPECT_EQ(move_limit(Goal::checkmate(10)), 10);
    EXPECT_EQ(move_limit(Goal::all_of({Goal::trap_piece(sq("c8"), 6), Goal::survive(4)})), 4);
    EXPECT_EQ(move_limit(Goal::play_line({"e2e4"})), 0);
}

TEST(PracticeView, MovesLeftCountsOnlyTheLearner) {
    Scenario s;
    s.learner = Color::White;
    s.goal = Goal::checkmate(3);
    Game g(Position::start());
    EXPECT_EQ(practice_progress(s, g).text, "3 moves left (of 3)");
    g.play_uci("e2e4");
    g.play_uci("e7e5");
    g.play_uci("g1f3");
    const PracticeProgress p = practice_progress(s, g);
    EXPECT_EQ(p.learner_moves, 2);
    EXPECT_EQ(p.moves_left, 1);
    EXPECT_EQ(p.text, "1 move left (of 3)");
}

TEST(PracticeView, LineProgress) {
    Scenario s;
    s.learner = Color::Black;
    s.goal = Goal::play_line({"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6"});  // Black has three moves
    Game g(Position::start());
    EXPECT_EQ(practice_progress(s, g).text, "Line: move 1 of 3");
    g.play_uci("e2e4");
    g.play_uci("e7e5");
    EXPECT_EQ(practice_progress(s, g).text, "Line: move 2 of 3");
    EXPECT_EQ(practice_progress(s, g).moves_left, 2);
}

// --- the puzzle run's score -----------------------------------------------------------

TEST(PuzzleRunScore, StreaksAndBest) {
    PuzzleRunScore score;
    for (const PuzzleVerdict v : {PuzzleVerdict::Solved, PuzzleVerdict::Correct, PuzzleVerdict::Solved, PuzzleVerdict::Illegal,
                                  PuzzleVerdict::Solved})
        score.record(v);
    EXPECT_EQ(score.streak(), 3);
    EXPECT_EQ(score.best_streak(), 3);
    score.record(PuzzleVerdict::Wrong);
    EXPECT_EQ(score.streak(), 0);
    EXPECT_EQ(score.best_streak(), 3);
    EXPECT_EQ(score.last(), PuzzleVerdict::Wrong);
    score.record(PuzzleVerdict::Solved);
    EXPECT_EQ(score.streak(), 1);
    score.reset();
    EXPECT_EQ(score.best_streak(), 0);
    EXPECT_FALSE(score.last());
}

TEST(PuzzleRunScore, EndReasons) {
    ManualClock clock;
    Lesson mate{.category = "Checkmates", .name = "Back rank", .fen = "6k1/5ppp/8/8/8/8/8/R5K1 w - - 0 1",
                .learner = Color::White, .line = {}, .goal_mate = true, .text = {}, .done = {}};
    PuzzleRun timed({mate, mate, mate, mate}, 1min, clock);
    timed.start();
    EXPECT_EQ(puzzle_run_end_reason(timed), "");
    clock.advance(61s);
    EXPECT_EQ(puzzle_run_end_reason(timed), "Time is up");

    PuzzleRun struck({mate, mate, mate, mate}, 1min, clock);
    struck.start();
    for (int i = 0; i < 3; ++i) struck.play(*parse_uci(struck.position(), "g1f1"));
    EXPECT_EQ(puzzle_run_end_reason(struck), "3 strikes");

    PuzzleRun done({mate}, 1min, clock);
    done.start();
    EXPECT_EQ(done.play(*parse_uci(done.position(), "a1a8")), PuzzleVerdict::Solved);
    EXPECT_EQ(puzzle_run_end_reason(done), "Out of puzzles");
}

// --- the variant router ------------------------------------------------------------

TEST(VariantRouter, SendsEachVariantToAnEngineThatPlaysIt) {
    PickyEngine stockfish({Variant::Standard, Variant::Chess960});
    PickyEngine own({AllVariants.begin(), AllVariants.end()});
    VariantRouter router(stockfish, &own);
    EXPECT_EQ(router.route(Variant::Standard), &stockfish);
    EXPECT_EQ(router.route(Variant::Atomic), &own);
    for (const Variant v : AllVariants) EXPECT_TRUE(router.supports(v));
    router.search_async({.fen = Position::start().fen(), .variant = Variant::Crazyhouse}, [](SearchOutcome) {});
    router.search_async({.fen = Position::start().fen(), .variant = Variant::Chess960}, [](SearchOutcome) {});
    EXPECT_EQ(own.requests, std::vector<Variant>{Variant::Crazyhouse});
    EXPECT_EQ(stockfish.requests, std::vector<Variant>{Variant::Chess960});
    router.cancel_pending();
    EXPECT_EQ(stockfish.cancels, 1);
    EXPECT_EQ(own.cancels, 1);
}

TEST(VariantRouter, WithoutAFallbackUnsupportedSearchesFail) {
    PickyEngine stockfish({Variant::Standard});
    VariantRouter router(stockfish, nullptr);
    EXPECT_FALSE(router.supports(Variant::Atomic));
    std::optional<SearchOutcome> got;
    router.search_async({.fen = Position::start().fen(), .variant = Variant::Atomic}, [&](SearchOutcome o) { got = std::move(o); });
    ASSERT_TRUE(got);
    EXPECT_FALSE(*got);
    EXPECT_TRUE(stockfish.requests.empty());
}

TEST(SwitchableEngine, ForwardsWhatItsTargetPlays) {
    PickyEngine stockfish({Variant::Standard, Variant::Chess960});
    SwitchableEngine e;
    EXPECT_FALSE(e.supports(Variant::Standard));
    e.set_target(&stockfish);
    EXPECT_TRUE(e.supports(Variant::Chess960));
    EXPECT_FALSE(e.supports(Variant::Crazyhouse));
}

// --- variant games in the GameController --------------------------------------------

namespace {
struct VariantGame : ::testing::Test {
    ManualEngine player, coach;
    ManualExecutor executor;
    ManualClock time;
    GameController gc{player, coach, executor, time};
};
}  // namespace

TEST_F(VariantGame, PlayingBlackTheEngineMovesFirstInTheVariant) {
    gc.new_game(Position::start(Variant::Crazyhouse), Color::Black);
    EXPECT_EQ(gc.state(), GameState::EngineThinking);
    ASSERT_EQ(player.pending(), 1u);
    EXPECT_EQ(player.request().variant, Variant::Crazyhouse);
    ASSERT_GE(coach.pending(), 1u);
    EXPECT_EQ(coach.request().variant, Variant::Crazyhouse);
    player.reply("e2e4");
    executor.drain();
    EXPECT_EQ(gc.state(), GameState::PlayerToMove);
    EXPECT_EQ(gc.game().moves().size(), 1u);
}

TEST_F(VariantGame, AKingOnTheHillEndsTheGame) {
    gc.new_game(fen("8/8/8/8/8/4K3/8/k7 w - - 0 1", Variant::KingOfTheHill), Color::White);
    ASSERT_EQ(gc.state(), GameState::PlayerToMove);
    ASSERT_TRUE(gc.play(*parse_uci(gc.game().position(), "e3e4")));
    EXPECT_EQ(gc.state(), GameState::GameOver);
    EXPECT_EQ(gc.end(), (GameEnd{Outcome::WhiteWins, Ending::VariantWin, VariantEnd::KingOfTheHill}));
}

TEST_F(VariantGame, TheThirdCheckEndsTheGame) {
    gc.new_game(fen("4k3/8/8/8/8/8/8/R3K3 w - - 0 1 +2+0", Variant::ThreeCheck), Color::White);
    ASSERT_TRUE(gc.play(*parse_uci(gc.game().position(), "a1a8")));
    EXPECT_EQ(gc.end(), (GameEnd{Outcome::WhiteWins, Ending::VariantWin, VariantEnd::ThreeChecks}));
}

TEST_F(VariantGame, AnalysesAreKeptApartPerVariant) {
    // The same FEN in standard chess and in atomic: two analyses, not one.
    const Position atomic = Position::start(Variant::Atomic);
    gc.new_game(atomic, Color::White);
    const std::size_t asked = coach.pending();
    gc.request_analysis(atomic.fen(), 100ms, Variant::Standard);
    ASSERT_EQ(coach.pending(), asked + 1);
    EXPECT_EQ(coach.request(asked).variant, Variant::Standard);
    while (coach.pending() > 0) coach.reply("e2e4", Score::cp(coach.request().variant == Variant::Atomic ? 300 : 20));
    executor.drain();
    ASSERT_TRUE(gc.analysis(atomic.fen()));
    ASSERT_TRUE(gc.analysis(atomic.fen(), Variant::Standard));
    EXPECT_EQ(gc.analysis(atomic.fen())->score(), Score::cp(300));
    EXPECT_EQ(gc.analysis(atomic.fen(), Variant::Standard)->score(), Score::cp(20));
}

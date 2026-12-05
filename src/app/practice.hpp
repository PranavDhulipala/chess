#pragma once
// Practice scenarios (track 13): a position, a side for the learner, an
// opponent and a goal. "Stop the passed pawn", "trap the bishop", "mate with
// king and rook in 20 moves", "hold the draw for 15 moves", and opening traps
// played as a line of moves (the Lesson line format).
//
//   Scenario ──► PracticeController ──► IEngine (the opponent; FakeEngine/ManualEngine in tests)
//                       │
//                       └──► GoalTracker: after every half-move, Pending / Achieved / Failed
//
// Goals compose: Goal::all_of({Goal::trap_piece(c8, 6), Goal::survive(6)}).
// The controller follows the threading rule of the app layer: one owner
// thread; engine callbacks come back through the Executor.

#include <chrono>
#include <cstdint>
#include <memory>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/executor.hpp"
#include "app/hint.hpp"
#include "core/game.hpp"
#include "core/variant.hpp"
#include "engine/engine.hpp"

namespace chess {

enum class GoalKind : std::uint8_t {
    PreventPromotion,  // the opponent never keeps a new queen (for `moves` learner moves, or until its pawns are gone)
    TrapPiece,         // win (or trap) the opponent's piece that starts on `square`
    Checkmate,         // mate within `moves` learner moves
    HoldDraw,          // don't lose and don't let the opponent promote, for `moves` moves or to a draw
    ConvertWin,        // win (mate, or a variant win) within `moves`
    Survive,           // still not lost after `moves` learner moves
    ReachSquare,       // a learner `piece` (None: any) stands on `square` within `moves`
    WinMaterial,       // gain `material` points (1/3/3/5/9) within `moves`, kept after the reply
    Line,              // play the learner's moves of `line`; the opponent answers from it
    AllOf,             // every goal in `parts`
};

struct Goal {
    GoalKind kind = GoalKind::Survive;
    int moves = 0;                       // a limit in learner moves; 0: none
    Square square = NoSquare;            // TrapPiece, ReachSquare
    PieceType piece = PieceType::None;   // ReachSquare
    int material = 0;                    // WinMaterial, in points
    std::vector<std::string> line{};     // Line: UCI moves of both sides, from the start position
    std::vector<Goal> parts{};           // AllOf

    static Goal prevent_promotion(int moves) { return {.kind = GoalKind::PreventPromotion, .moves = moves}; }
    static Goal trap_piece(Square s, int moves) { return {.kind = GoalKind::TrapPiece, .moves = moves, .square = s}; }
    static Goal checkmate(int moves) { return {.kind = GoalKind::Checkmate, .moves = moves}; }
    static Goal hold_draw(int moves) { return {.kind = GoalKind::HoldDraw, .moves = moves}; }
    static Goal convert_win(int moves) { return {.kind = GoalKind::ConvertWin, .moves = moves}; }
    static Goal survive(int moves) { return {.kind = GoalKind::Survive, .moves = moves}; }
    static Goal reach_square(Square s, PieceType p, int moves) {
        return {.kind = GoalKind::ReachSquare, .moves = moves, .square = s, .piece = p};
    }
    static Goal win_material(int points, int moves) {
        return {.kind = GoalKind::WinMaterial, .moves = moves, .material = points};
    }
    static Goal play_line(std::vector<std::string> uci) { return {.kind = GoalKind::Line, .line = std::move(uci)}; }
    static Goal all_of(std::vector<Goal> goals) { return {.kind = GoalKind::AllOf, .parts = std::move(goals)}; }

    // The Line goal inside this one (itself or a part), if any: the opponent plays from it.
    const Goal* find_line() const;
    // "Mate within 10 moves", "Trap the piece on c8 within 6 moves and survive 6 moves".
    std::string describe() const;
};

// Points of material: pawn 1, knight 3, bishop 3, rook 5, queen 9 (pockets count in crazyhouse).
int material(const Position& pos, Color c);

// The piece on `s` is attacked, and every move it has lands on a square that
// is attacked after the move (unless it captures something worth at least as
// much). The piece is lost: "trapped". False for an empty square or a king.
bool is_trapped(const Position& pos, Square s);

enum class GoalStatus : std::uint8_t { Pending, Achieved, Failed };
std::string_view to_string(GoalStatus s);

// Follows one goal through a game, half-move by half-move.
class GoalTracker {
public:
    GoalTracker() = default;
    GoalTracker(Goal goal, Color learner, const Position& start);

    // After every half-move (`before` is the position the move was played in).
    // `result` is the game's result after it; the first form uses
    // game_result(after), which can't see repetitions (Game::result() can).
    void on_move(const Position& before, const Move& m, const Position& after);
    void on_move(const Position& before, const Move& m, const Position& after, const GameResult& result);
    GoalStatus status() const { return status_; }
    const std::string& reason() const { return reason_; }  // why it failed, or how it was achieved
    const Goal& goal() const { return goal_; }
    int learner_moves() const { return learner_moves_; }

    // Line goals: the next move of the line (either side), if any.
    std::optional<std::string> next_line_move() const;

private:
    void settle(GoalStatus s, std::string why);
    void update(const Position& before, const Move& m, const Position& after, const GameResult& g);
    bool out_of_moves() const { return goal_.moves > 0 && learner_moves_ >= goal_.moves; }

    Goal goal_;
    Color learner_ = Color::White;
    GoalStatus status_ = GoalStatus::Pending;
    std::string reason_;
    int learner_moves_ = 0;
    Square tracked_ = NoSquare;  // TrapPiece: where the target piece is now
    Square promoted_at_ = NoSquare;  // holding goals: an opponent promotion the learner may still capture
    int start_balance_ = 0;      // WinMaterial: learner minus opponent at the start
    std::size_t line_step_ = 0;  // Line: next index into goal_.line
    std::vector<GoalTracker> parts_;
};

// Who the learner plays against.
struct Opponent {
    int level = 11;                         // 1..11, as in levels(): strength and think time
    std::chrono::milliseconds movetime{0};  // 0: the level's time
};

struct Scenario {
    std::string id;        // "pawn-1"
    std::string category;  // "Stop the passed pawn"
    std::string name;
    std::string fen;
    Variant variant = Variant::Standard;
    Color learner = Color::White;
    Opponent opponent;
    Goal goal;
    std::string text;      // the task (simple HTML, like lessons)
    std::string done;      // shown when achieved
    // The learner's key moves (UCI), in order, for engine scenarios: the
    // hint shows them, and the scenario check plays them before letting
    // Stockfish take over the learner's side. Empty: no hint.
    std::vector<std::string> solution;
    bool uses_engine() const { return goal.find_line() == nullptr; }
};

// Reads scenarios.json (an array of objects; see data/scenarios.json). Checks
// every FEN in its variant and every line move.
std::expected<std::vector<Scenario>, std::string> parse_scenarios(std::string_view json);
std::expected<std::vector<Scenario>, std::string> load_scenarios(const std::string& path);

enum class PracticeVerdict : std::uint8_t {
    Ignored,   // not the learner's turn, nothing running, or already decided
    Illegal,   // not a legal move
    Accepted,  // played; the scenario goes on
    WrongMove, // a Line goal, and not the move of the line (nothing is played)
    Achieved,  // played, and the goal is reached
    Failed,    // played, and the goal can no longer be reached
};

struct PracticeMoveResult {
    PracticeVerdict verdict = PracticeVerdict::Ignored;
    std::string san;
};

class PracticeListener {
public:
    virtual ~PracticeListener() = default;
    virtual void practice_changed() {}                            // a move, busy, started, stopped
    virtual void practice_finished(GoalStatus /*s*/, const std::string& /*reason*/) {}
    virtual void practice_error(const std::string& /*message*/) {}  // the engine failed
};

class PracticeController {
public:
    PracticeController(IEngine& engine, Executor& executor, std::chrono::milliseconds line_delay = std::chrono::milliseconds(500));
    ~PracticeController();
    PracticeController(const PracticeController&) = delete;
    PracticeController& operator=(const PracticeController&) = delete;

    void set_listener(PracticeListener* l) { listener_ = l; }

    // Starts `s`. Fails if its FEN is broken or the engine can't play its variant.
    std::expected<void, std::string> start(Scenario s);
    void retry();   // the same scenario from the start
    void stop();    // drops a pending engine reply

    bool active() const { return scenario_.has_value(); }
    const Scenario& scenario() const { return *scenario_; }
    const Game& game() const { return game_; }
    GoalStatus status() const { return tracker_.status(); }
    const std::string& reason() const { return tracker_.reason(); }
    bool busy() const { return busy_; }  // the opponent is thinking
    bool can_move() const;

    PracticeMoveResult play(const Move& m);
    // The learner's next move of the line (or of the scenario's solution), in
    // two steps: first the piece, then the move.
    std::optional<Hint> hint();

private:
    void opponent_turn();
    void opponent_move(const std::string& uci);
    void apply(const Move& m);
    void changed();

    IEngine& engine_;
    Executor& executor_;
    std::chrono::milliseconds line_delay_;
    PracticeListener* listener_ = nullptr;

    std::optional<Scenario> scenario_;
    Game game_;
    GoalTracker tracker_;
    bool busy_ = false;
    std::uint64_t generation_ = 0;  // replies for an older generation are dropped
    // Posted tasks hold a weak_ptr to this: a reply arriving after the controller is gone is dropped.
    std::shared_ptr<char> alive_ = std::make_shared<char>();
    int hint_step_ = 0;
};

}  // namespace chess

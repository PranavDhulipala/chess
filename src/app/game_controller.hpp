#pragma once
// GameController: a game against the engine, with a coach, clocks and
// undo/redo, and no Qt. The window shows it; tests drive it with fake engines.
//
// State machine (see docs/architecture.md):
//
//            new_game                   play()
//   Idle ─────────────► PlayerToMove ──────────► EngineThinking
//    ▲  ◄── pause() ──      │   ▲   ◄── engine moved ──   │
//    │                hint()│   │analysis                 │
//    │                      ▼   │arrived                  │
//    │                  CoachAnalysing                    │
//    │                                                    ▼
//    └────────── new_game ───────── GameOver ◄── mate, draw, resign, flag
//                                     │ undo()
//                                     └──► PlayerToMove / EngineThinking
//
// Threading: every public function must be called on the owner thread (the
// thread that runs the Executor's tasks). Engine callbacks only post() to the
// executor; the posted task checks a generation number, so a result for a
// position that was abandoned meanwhile (new game, undo, pause) is dropped.
//
// Observers: GameListener methods are called on the owner thread, after the
// controller's state is consistent. Listeners read the controller; they must
// not call commands (play, undo, ...) from inside a notification.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "app/clock.hpp"
#include "app/commands.hpp"
#include "app/executor.hpp"
#include "app/hint.hpp"
#include "engine/engine.hpp"

namespace chess {

enum class GameState { Idle, PlayerToMove, EngineThinking, CoachAnalysing, GameOver };
std::string_view to_string(GameState s);

// The transition table: true if the controller may go from `from` to `to`.
// Staying in the same state is not a transition.
bool can_transition(GameState from, GameState to);

// How a game ended. The first ones come from the board, the rest from people (or clocks).
enum class Ending {
    None, Checkmate, Stalemate, FiftyMoveRule, ThreefoldRepetition, InsufficientMaterial,
    Resignation, DrawAgreed, Timeout,
    VariantWin,  // track 13: a variant rule decided it (see GameEnd::variant)
};
struct GameEnd {
    Outcome outcome = Outcome::Ongoing;
    Ending ending = Ending::None;
    VariantEnd variant = VariantEnd::None;  // which rule, for Ending::VariantWin
    bool operator==(const GameEnd&) const = default;
};

// Could `c` still checkmate with the material it has (with the opponent's
// help)? A lone king, or king and one minor piece against a lone king, can't.
// Used when a flag falls: if the opponent can't mate, the game is a draw.
bool has_mating_material(const Position& pos, Color c);

// Does the engine accept a draw offer? `engine_view` is the evaluation from
// the engine's side: it accepts unless it is clearly better.
bool accepts_draw(const Score& engine_view);

struct GameSettings {
    int level = 3;                      // index into levels()
    TimeControl time_control{};         // disabled: no clocks
    Millis min_engine_delay{450};       // don't answer instantly: easier to follow
    Millis analysis_time{700};          // coach search time per position
};

class GameListener {
public:
    virtual ~GameListener() = default;
    virtual void state_changed(GameState /*from*/, GameState /*to*/) {}
    virtual void position_changed() {}                       // a move was played or taken back, or a new game
    virtual void analysis_ready(const std::string& /*fen*/) {}
    virtual void feedback_ready(std::size_t /*ply*/) {}      // notes()[ply].feedback was just set
    virtual void hint_ready(const Hint&) {}
    virtual void draw_answered(bool /*accepted*/) {}
    virtual void engine_error(const std::string& /*what*/) {}
};

class GameController {
public:
    GameController(IEngine& player, IEngine& coach, Executor& executor, const ClockSource& clock);
    GameController(const GameController&) = delete;
    GameController& operator=(const GameController&) = delete;

    void add_listener(GameListener* l);
    void remove_listener(GameListener* l);

    void set_settings(const GameSettings& s) { settings_ = s; }  // level: from the next engine move; clock: from the next game
    const GameSettings& settings() const { return settings_; }

    // --- commands
    void new_game(const Position& start, Color me);
    bool play(const Move& m);   // the player's move; false if it's not allowed now
    bool undo();                // take back to the player's previous turn
    bool redo();
    void hint();                // first the piece, then the move
    void offer_draw();
    void resign();
    void pause();
    void resume();
    void tick();                // checks the clocks for a fallen flag; call it often (the UI uses a timer)
    // Shows a stored game for replay (the Games panel): GameOver at once, with
    // `end` (GameEnd{} for an unfinished one), no engine moves, no undo, no clocks.
    void review(const Game& game, Color me, GameEnd end);
    // Continues a game already in progress (an online game joined midway):
    // like new_game() from the game's start with its moves played, no clocks.
    void resume_game(const Game& game, Color me);
    // Ends the game for a reason the board and the clock don't know about:
    // an online opponent resigned or left. Ignored if no game is running.
    void end_game(GameEnd e);
    // Asks the coach about any position (cached by FEN and variant; the
    // variant defaults to the current game's). analysis_ready() tells when it's in.
    void request_analysis(const std::string& fen, Millis time, std::optional<Variant> variant = std::nullopt);

    // --- queries
    GameState state() const { return state_; }
    bool started() const { return started_; }
    bool paused() const { return paused_; }
    bool reviewing() const { return reviewing_; }  // the game came from review()
    bool my_turn() const { return state_ == GameState::PlayerToMove || state_ == GameState::CoachAnalysing; }
    bool can_undo() const { return started_ && history_.can_undo(); }
    bool can_redo() const { return started_ && history_.can_redo(); }
    Color me() const { return me_; }
    const Game& game() const { return record_.game; }
    const std::vector<PlyNote>& notes() const { return record_.notes; }
    const ChessClock& clock() const { return record_.clock; }
    const GameEnd& end() const { return end_; }
    const std::string& last_error() const { return error_; }
    const SearchResult* analysis(const std::string& fen, std::optional<Variant> variant = std::nullopt) const;

private:
    void set_state(GameState to);
    void enter_turn();                 // decide who moves next: the player, the engine, or nobody (game over)
    bool finish_if_over();
    void finish(GameEnd e);
    void abandon_engine_work();        // stale engine results must be ignored from now on
    void request_engine_move();
    void on_engine_result(std::uint64_t generation, ClockSource::TimePoint started, const SearchOutcome& outcome);
    void apply_engine_move(const std::string& uci);
    void on_analysis(const std::string& key, const std::string& fen, const SearchOutcome& outcome);
    Variant game_variant() const { return record_.game.start_position().variant(); }
    // analysis_ is keyed by FEN, prefixed with the variant outside standard chess
    // (an atomic FEN reads exactly like a standard one).
    static std::string analysis_key(const std::string& fen, Variant v);
    void update_feedback();
    void deliver_hint();
    void answer_draw();
    bool check_flag();
    void moved();                      // after any change of the move list
    void load(const Game& game, Color me);  // review() and resume_game()

    template <typename F>
    void notify(F f) {
        const auto copy = listeners_;  // a listener may unsubscribe while being notified
        for (GameListener* l : copy) f(*l);
    }

    IEngine& player_;
    IEngine& coach_;
    Executor& executor_;
    const ClockSource& clock_source_;
    GameSettings settings_;
    std::vector<GameListener*> listeners_;

    GameState state_ = GameState::Idle;
    bool started_ = false;
    bool paused_ = false;
    bool reviewing_ = false;
    GameRecord record_;
    CommandHistory history_;
    Color me_ = Color::White;
    GameEnd end_;
    std::string error_;
    std::uint64_t generation_ = 0;     // bumped whenever pending engine moves become stale
    int hint_step_ = 0;
    bool pending_hint_ = false;        // waiting in CoachAnalysing for...
    bool pending_draw_ = false;

    std::unordered_map<std::string, SearchResult> analysis_;  // by FEN
    std::unordered_set<std::string> analysis_requested_;
};

}  // namespace chess

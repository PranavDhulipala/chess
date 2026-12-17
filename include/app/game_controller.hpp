/**
 * @file game_controller.hpp
 * @brief A game against the engine, with a coach, clocks, undo/redo and
 *        strategies, and no Qt. The window shows it; tests drive it with fake engines.
 *
 * State machine:
 *
 *            new_game                   play()
 *   Idle ─────────────► PlayerToMove ──────────► EngineThinking
 *    ▲  ◄── pause() ──      │   ▲   ◄── engine moved ──   │
 *    │          offer_draw()│   │analysis                 │
 *    │                      ▼   │arrived                  │
 *    │                  CoachAnalysing                    │
 *    │                                                    ▼
 *    └────────── new_game ───────── GameOver ◄── mate, draw, resign, flag
 *                                     │ undo()
 *                                     └──► PlayerToMove / EngineThinking
 *
 * Threading: every public function must be called on the owner thread (the
 * thread that runs the Executor's tasks). Engine callbacks only post() to the
 * executor; the posted task checks a generation number, so a result for a
 * position that was abandoned meanwhile (new game, undo, pause) is dropped.
 *
 * Observers: GameListener methods are called on the owner thread, after the
 * controller's state is consistent. Listeners read the controller; they must
 * not call commands (play, undo, ...) from inside a notification.
 */
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "app/clock.hpp"
#include "app/coach.hpp"
#include "app/commands.hpp"
#include "app/executor.hpp"
#include "app/plan.hpp"
#include "app/strategy.hpp"
#include "engine/engine.hpp"

namespace chess {

/** @brief Where a GameController is in its state machine (see the diagram at the top of the file). */
enum class GameState { Idle, PlayerToMove, EngineThinking, CoachAnalysing, GameOver };

/**
 * @brief The transition table of the state machine.
 * @param from The current state.
 * @param to The state to go to.
 * @return True if the controller may go from `from` to `to`; staying in the
 *         same state is not a transition, so `from == to` gives false.
 */
bool can_transition(GameState from, GameState to);

/**
 * @brief How a game ended. Checkmate to InsufficientMaterial come from the
 *        board; the rest from the players or the clock.
 */
enum class Ending {
    None, Checkmate, Stalemate, FiftyMoveRule, ThreefoldRepetition, InsufficientMaterial,
    Resignation, DrawAgreed, Timeout,
};

/** @brief The result of a game and how it came about. */
struct GameEnd {
    Outcome outcome = Outcome::Ongoing;
    Ending ending = Ending::None;
    bool operator==(const GameEnd&) const = default;
};

/**
 * @brief Whether a side could still checkmate with its material, given help
 *        from the opponent.
 *
 * A lone king, or king and one minor piece against a lone king, can't. Used
 * when a flag falls: if the opponent can't mate, the game is a draw.
 * @param pos The position.
 * @param c The side whose material is checked.
 * @return False only when `c` cannot possibly mate.
 */
bool has_mating_material(const Position& pos, Color c);

/**
 * @brief Whether the engine accepts a draw offer: it does unless it is clearly better.
 * @param engine_view The evaluation from the engine's point of view.
 * @return True if the engine agrees to the draw.
 */
bool accepts_draw(const Score& engine_view);

/** @brief Settings of a GameController that the player can change. */
struct GameSettings {
    int level = 3;                      // index into levels()
    TimeControl time_control{};         // disabled: no clocks
    Millis min_engine_delay{450};       // don't answer instantly: easier to follow
    Millis analysis_time{700};          // coach search time per position
    bool coach = true;                  // analyse and grade moves (off against a person online)
};

/**
 * @brief Observer of a GameController. Every method has an empty default.
 * @note Called on the owner thread. A listener must not call commands
 *       (play, undo, ...) from inside a notification.
 */
class GameListener {
public:
    virtual ~GameListener() = default;
    /** @brief The state machine moved from one state to another. */
    virtual void state_changed(GameState /*from*/, GameState /*to*/) {}
    /** @brief A move was played or taken back, or a new game started. */
    virtual void position_changed() {}
    /** @brief The coach's analysis of the position with this FEN is in (see GameController::analysis()). */
    virtual void analysis_ready(const std::string& /*fen*/) {}
    /** @brief notes()[ply].feedback was just set. */
    virtual void feedback_ready(std::size_t /*ply*/) {}
    /** @brief The engine answered a draw offer. */
    virtual void draw_answered(bool /*accepted*/) {}
    /** @brief The engine or the coach failed; the game is paused if it was the engine's move. */
    virtual void engine_error(const std::string& /*what*/) {}
    /** @brief A plan was set or cleared, or its advice or judgement came in. */
    virtual void plan_changed() {}
};

/**
 * @brief Picks the moves that fit an idea in words (a strategy's Fuzzy goal).
 *        In the app this is the language model.
 */
class IMoveJudge {
public:
    virtual ~IMoveJudge() = default;
    /**
     * @brief Asks which of the candidate moves fit the idea.
     * @param pos The position the moves are played in.
     * @param idea The idea in words, for example "attack the king".
     * @param candidates The moves to choose from.
     * @param done Called once, on any thread, with a subset of `candidates`
     *        (all of them if the judge can't tell).
     */
    virtual void judge_async(const Position& pos, const std::string& idea, const std::vector<Move>& candidates,
                             std::function<void(std::vector<Move>)> done) = 0;
};

/**
 * @brief Runs a game between the player and an engine, with a coach that
 *        grades the player's moves.
 * @note Not thread-safe: call everything on the owner thread (see the top of the file).
 */
class GameController {
public:
    /**
     * @brief Creates an idle controller. All references must outlive it.
     * @param player The engine that plays against the player.
     * @param coach The engine that analyses positions and grades moves.
     * @param executor Runs engine results on the owner thread.
     * @param clock Where the time comes from (for the chess clocks and the engine delay).
     */
    GameController(IEngine& player, IEngine& coach, Executor& executor, const ClockSource& clock);
    GameController(const GameController&) = delete;
    GameController& operator=(const GameController&) = delete;

    /**
     * @brief Subscribes a listener. It is not owned and must outlive the controller.
     * @param l The listener.
     */
    void add_listener(GameListener* l);

    /**
     * @brief Replaces the settings.
     * @param s The new settings. The level applies from the next engine move,
     *        the time control from the next game.
     */
    void set_settings(const GameSettings& s) { settings_ = s; }
    /** @brief The current settings. */
    const GameSettings& settings() const { return settings_; }

    // --- commands

    /**
     * @brief Starts a new game, abandoning any running one and its strategies.
     * @param start The starting position.
     * @param me The side the player plays; the engine plays the other one.
     */
    void new_game(const Position& start, Color me);
    /**
     * @brief Plays the player's move.
     * @param m The move.
     * @return False if it is not the player's turn, the player's flag has
     *         fallen, or the move is illegal.
     */
    bool play(const Move& m);
    /**
     * @brief Takes moves back to the player's previous turn (one move if the
     *        engine plays both sides). Reopens a finished game.
     * @return False if there is nothing to undo.
     */
    bool undo();
    /**
     * @brief Replays moves taken back by undo(), up to the player's next turn.
     * @return False if there is nothing to redo or the game is over.
     */
    bool redo();
    /**
     * @brief Swaps sides mid-game: the engine takes over the side the player
     *        was playing and the player plays the other one. Cancels a pending engine move.
     * @return False if no game is running (not started, over, or a stored game under review).
     */
    bool switch_sides();
    /**
     * @brief Sets who plays a side: the engine, or the person at the board.
     *
     * Engine on neither side: the person plays both. Engine on both: the
     * engine plays itself from here. Takes effect at once: if the side to
     * move changes hands, a pending engine move is cancelled or a new one is started.
     * @param side The side.
     * @param engine True for the engine, false for the person.
     * @return False if no game is running.
     */
    bool set_engine_plays(Color side, bool engine);
    /**
     * @brief Sets a strategy (see strategy.hpp) for the side that owns it,
     *        replacing that side's strategy; each side can have its own.
     *
     * When the engine plays that side, it plays the best move that follows
     * the strategy, even a move it would never choose; the coach says what
     * that costs (plan_advice()).
     * @param s The strategy. Its `ply` is set here to the current move number.
     * @return What's wrong with it; empty if it was set.
     */
    std::vector<std::string> set_strategy(Strategy s);
    /**
     * @brief The simplest strategy: get one piece to a square.
     * @param piece The square the piece stands on now; its colour picks the side.
     * @param target The square it should reach.
     * @return False if there is no piece there or the strategy is invalid.
     */
    bool set_goal(Square piece, Square target);
    /**
     * @brief Removes a side's strategy. A pending engine move for that side is restarted without it.
     * @param side The side.
     */
    void clear_strategy(Color side);
    /**
     * @brief Sets the judge for Fuzzy goals. Without one, a Fuzzy goal's moves
     *        only keep the strategy's constraints.
     * @param judge The judge, not owned; nullptr for none.
     */
    void set_judge(IMoveJudge* judge) { judge_ = judge; }
    /**
     * @brief Offers the engine a draw. If the position isn't analysed yet, the
     *        controller waits in CoachAnalysing; draw_answered() gives the answer.
     */
    void offer_draw();
    /** @brief Resigns for the player (for the side to move when one person plays both sides). */
    void resign();
    /** @brief Stops the clocks and any engine move; resume() continues. */
    void pause();
    /** @brief Continues a paused game. */
    void resume();
    /** @brief Checks the clocks for a fallen flag; call it often (the UI uses a timer). */
    void tick();
    /**
     * @brief Shows a finished game for replay (Open game): GameOver at once,
     *        no engine moves, no undo, no clocks.
     * @param game The game.
     * @param me The side shown at the bottom.
     * @param end How it ended, if the board alone can't tell (resignation, time...).
     */
    void review(const Game& game, Color me, GameEnd end);
    /**
     * @brief Continues an unfinished game (Open game): like new_game() from
     *        the game's start with its moves played, but no clocks. The moves
     *        can't be taken back.
     * @param game The game.
     * @param me The side the player plays.
     */
    void resume_game(const Game& game, Color me);
    /**
     * @brief Ends the game from outside (an online game's result comes from the host).
     * @param end The result; ignored if the game is already over or `end` is Ongoing.
     */
    void end_game(GameEnd end);
    /**
     * @brief Asks the coach about any position; analysis_ready() tells when
     *        it's in. Cached by FEN: a position is analysed once.
     * @param fen The position.
     * @param time The search time.
     */
    void request_analysis(const std::string& fen, Millis time);

    // --- queries

    /** @brief The current state. */
    GameState state() const { return state_; }
    /** @brief Whether a game was started (or loaded). */
    bool started() const { return started_; }
    /** @brief Whether the game is paused (by pause() or an engine error). */
    bool paused() const { return paused_; }
    /** @brief Whether the game came from review(). */
    bool reviewing() const { return reviewing_; }
    /** @brief Whether the person at the board may move now. */
    bool my_turn() const { return state_ == GameState::PlayerToMove || state_ == GameState::CoachAnalysing; }
    /** @brief Whether undo() would do something. */
    bool can_undo() const { return started_ && history_.can_undo(); }
    /** @brief Whether redo() would do something. */
    bool can_redo() const { return started_ && history_.can_redo(); }
    /** @brief The side shown at the bottom; "you" in result messages. */
    Color me() const { return me_; }
    /** @brief Whether the engine moves for `side`. */
    bool engine_plays(Color side) const { return engine_plays_[static_cast<std::size_t>(side)]; }
    /** @brief The game so far. */
    const Game& game() const { return record_.game; }
    /** @brief One note per move of game(). */
    const std::vector<PlyNote>& notes() const { return record_.notes; }
    /** @brief The chess clocks. */
    const ChessClock& clock() const { return record_.clock; }
    /** @brief How the game ended (Ending::None while it runs). */
    const GameEnd& end() const { return end_; }
    /** @brief The last engine error message. */
    const std::string& last_error() const { return error_; }
    /**
     * @brief The coach's analysis of a position.
     * @param fen The position.
     * @return The analysis, or nullptr if it isn't in yet.
     */
    const SearchResult* analysis(const std::string& fen) const;
    /** @brief A side's strategy, if it has one. */
    const std::optional<Strategy>& strategy(Color side) const { return strategies_[static_cast<std::size_t>(side)]; }
    /**
     * @brief How far a side's strategy has got in the game so far.
     * @param side The side.
     * @return The progress, or nullopt if the side has no strategy.
     */
    std::optional<StrategyState> strategy_state(Color side) const;
    /**
     * @brief What the side to move's strategy allows here.
     * @return The allowed moves; mode Free if that side has no strategy.
     */
    StrategyMoves strategy_moves() const;
    /** @brief The moves that follow the side to move's strategy here (empty: any move). */
    std::vector<Move> plan_moves() const { return strategy_moves().moves; }
    /** @brief What following the plan costs: the plan's best move against the best move overall. */
    struct PlanAdvice {
        Move move{};
        Grade grade = Grade::Best;
        double cost = 0;  // win chance lost (0 .. 2), as in classify()
    };
    /**
     * @brief Following the side to move's plan here: its best move, and what
     *        it costs against the best move overall.
     * @return The advice, or nullopt with no plan or until the coach has both answers.
     */
    std::optional<PlanAdvice> plan_advice() const;

private:
    void set_state(GameState to);
    void enter_turn();                 // decide who moves next: the player, the engine, or nobody (game over)
    bool finish_if_over();
    void finish(GameEnd e);
    void abandon_engine_work();        // stale engine results must be ignored from now on
    void request_engine_move();
    void on_engine_result(std::uint64_t generation, ClockSource::TimePoint started, const SearchOutcome& outcome);
    void apply_engine_move(const std::string& uci);
    void engine_failed(std::string error);  // pause the game and tell the listeners
    void on_analysis(const std::string& key, const std::string& fen, const SearchOutcome& outcome);
    void update_feedback();
    std::string plan_key() const;      // the current position and its plan moves ("" if none)
    void request_plan_analysis();
    std::string judge_key() const;     // the position and the idea the judge is asked about ("" if none)
    void request_judgement();
    void answer_draw();
    bool check_flag();
    void moved();                      // after any change of the move list
    void reset(const Position& start, const TimeControl& tc, Color me);  // a fresh game, nothing played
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
    std::array<bool, 2> engine_plays_{false, true};  // by Color: the engine moves for this side
    void set_sides(Color me) {                      // the usual game: the engine plays the other side
        me_ = me;
        engine_plays_[static_cast<std::size_t>(me)] = false;
        engine_plays_[static_cast<std::size_t>(~me)] = true;
    }
    bool engine_plays_both() const { return engine_plays_[0] && engine_plays_[1]; }
    GameEnd end_;
    std::string error_;
    std::uint64_t generation_ = 0;     // bumped whenever pending engine moves become stale
    bool pending_draw_ = false;        // waiting in CoachAnalysing to answer a draw offer

    std::unordered_map<std::string, SearchResult> analysis_;  // by FEN
    std::unordered_set<std::string> analysis_requested_;
    std::array<std::optional<Strategy>, 2> strategies_{};  // by Color
    IMoveJudge* judge_ = nullptr;
    std::unordered_map<std::string, std::vector<Move>> judged_;  // by judge_key()
    std::unordered_set<std::string> judge_requested_;
    std::unordered_map<std::string, SearchResult> plan_analysis_;  // by plan_key()
    std::unordered_set<std::string> plan_requested_;
};

}  // namespace chess

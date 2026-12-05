#include "app/game_controller.hpp"

#include <algorithm>
#include <cassert>
#include <utility>

#include "app/levels.hpp"
#include "core/notation.hpp"

namespace chess {

std::string_view to_string(GameState s) {
    switch (s) {
        case GameState::Idle: return "Idle";
        case GameState::PlayerToMove: return "PlayerToMove";
        case GameState::EngineThinking: return "EngineThinking";
        case GameState::CoachAnalysing: return "CoachAnalysing";
        case GameState::GameOver: return "GameOver";
    }
    return "?";
}

bool can_transition(GameState from, GameState to) {
    // BEGIN SOLUTION(track7): The transition table. Anything may go to Idle (pause, new game); the coach is only consulted on the player's turn; GameOver is left only by undo or a new game.
    using S = GameState;
    if (from == to) return false;
    switch (to) {
        case S::Idle: return true;
        case S::PlayerToMove: return true;                 // the engine moved, analysis arrived, undo, resume
        case S::EngineThinking: return true;               // the player moved, undo, resume
        case S::CoachAnalysing: return from == S::PlayerToMove;
        case S::GameOver: return true;
    }
    return false;
    // STUB return true;
    // END SOLUTION
}

bool has_mating_material(const Position& pos, Color c) {
    int minors = 0;
    bool opponent_has_pieces = false;
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (p.empty() || p.type == PieceType::King) continue;
        if (p.color != c) {
            opponent_has_pieces = true;
            continue;
        }
        if (p.type == PieceType::Bishop || p.type == PieceType::Knight) ++minors;
        else return true;  // pawn, rook or queen
    }
    // K+B or K+N can mate only if the other side has something to block its own king with.
    return minors >= 2 || (minors == 1 && opponent_has_pieces);
}

bool accepts_draw(const Score& engine_view) {
    return to_centipawns(engine_view) <= 25;
}

GameController::GameController(IEngine& player, IEngine& coach, Executor& executor, const ClockSource& clock)
    : player_(player), coach_(coach), executor_(executor), clock_source_(clock) {}

void GameController::add_listener(GameListener* l) { listeners_.push_back(l); }

void GameController::remove_listener(GameListener* l) { std::erase(listeners_, l); }

std::string GameController::analysis_key(const std::string& fen, Variant v) {
    return v == Variant::Standard ? fen : std::string(variant_id(v)) + ' ' + fen;
}

const SearchResult* GameController::analysis(const std::string& fen, std::optional<Variant> variant) const {
    const auto it = analysis_.find(analysis_key(fen, variant.value_or(game_variant())));
    return it == analysis_.end() ? nullptr : &it->second;
}

void GameController::set_state(GameState to) {
    if (to == state_) return;
    if (!can_transition(state_, to)) {
        assert(false && "illegal GameController state transition");
        return;
    }
    const GameState from = std::exchange(state_, to);
    notify([&](GameListener& l) { l.state_changed(from, to); });
}

void GameController::abandon_engine_work() {
    ++generation_;
    player_.cancel_pending();
    pending_hint_ = pending_draw_ = false;
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

void GameController::new_game(const Position& start, Color me) {
    abandon_engine_work();
    set_state(GameState::Idle);
    record_ = GameRecord{Game(start), {}, ChessClock(settings_.time_control, clock_source_)};
    history_.clear();
    me_ = me;
    end_ = {};
    error_.clear();
    started_ = true;
    paused_ = false;
    reviewing_ = false;
    hint_step_ = 0;
    record_.clock.start(start.side_to_move());
    moved();
    enter_turn();
}

void GameController::load(const Game& game, Color me) {
    abandon_engine_work();
    set_state(GameState::Idle);
    const Position& start = game.start_position();
    record_ = GameRecord{Game(start), {}, ChessClock(TimeControl{}, clock_source_)};
    for (const Move& m : game.moves()) {
        MoveCommand c(m);  // not in the history: a loaded move can't be taken back
        if (!c.execute(record_)) break;
    }
    history_.clear();
    me_ = me;
    end_ = {};
    error_.clear();
    started_ = true;
    paused_ = false;
    hint_step_ = 0;
    record_.clock.start(record_.game.position().side_to_move());
}

void GameController::review(const Game& game, Color me, GameEnd end) {
    load(game, me);
    reviewing_ = true;
    moved();
    if (!finish_if_over()) finish(end);  // the board knows best how it ended (mate, stalemate...)
}

void GameController::resume_game(const Game& game, Color me) {
    load(game, me);
    reviewing_ = false;
    moved();
    enter_turn();
}

void GameController::end_game(GameEnd e) {
    if (!started_ || state_ == GameState::GameOver) return;
    abandon_engine_work();
    finish(e);
}

bool GameController::play(const Move& m) {
    // BEGIN SOLUTION(track7): Only on the player's turn and with time left: run a MoveCommand, then let the engine answer (enter_turn).
    if (!my_turn() || check_flag()) return false;
    if (!history_.execute(std::make_unique<MoveCommand>(m), record_)) return false;
    pending_hint_ = pending_draw_ = false;
    moved();
    enter_turn();
    return true;
    // STUB return false;
    // END SOLUTION
}

bool GameController::undo() {
    if (!can_undo()) return false;
    // BEGIN SOLUTION(track7): Make pending engine results stale, then undo moves until it is the player's turn (or nothing is left); clear the ending and resume the clock.
    abandon_engine_work();
    history_.undo(record_);
    while (record_.game.position().side_to_move() != me_ && history_.can_undo()) history_.undo(record_);
    end_ = {};
    paused_ = false;
    record_.clock.resume();
    // END SOLUTION
    moved();
    enter_turn();
    return true;
}

bool GameController::redo() {
    if (!can_redo() || state_ == GameState::GameOver) return false;
    abandon_engine_work();
    history_.redo(record_);
    while (record_.game.position().side_to_move() != me_ && history_.can_redo()) history_.redo(record_);
    paused_ = false;
    record_.clock.resume();
    moved();
    enter_turn();
    return true;
}

void GameController::pause() {
    if (state_ == GameState::Idle || state_ == GameState::GameOver) return;
    abandon_engine_work();
    record_.clock.pause();
    paused_ = true;
    set_state(GameState::Idle);
}

void GameController::resume() {
    if (!paused_) return;
    paused_ = false;
    record_.clock.resume();
    enter_turn();
}

void GameController::resign() {
    if (!started_ || state_ == GameState::GameOver) return;
    abandon_engine_work();
    finish({me_ == Color::White ? Outcome::BlackWins : Outcome::WhiteWins, Ending::Resignation});
}

void GameController::hint() {
    if (!my_turn()) return;
    const std::string fen = record_.game.position().fen();
    if (!analysis(fen)) {
        pending_hint_ = true;
        request_analysis(fen, settings_.analysis_time);
        set_state(GameState::CoachAnalysing);
        return;
    }
    deliver_hint();
}

void GameController::deliver_hint() {
    const Position& pos = record_.game.position();
    const SearchResult* a = analysis(pos.fen());
    if (!a) return;
    const auto m = parse_uci(pos, a->bestmove);
    if (!m) return;
    hint_step_ = std::min(hint_step_ + 1, 2);
    Hint h{.from = m->from, .to = std::nullopt, .san = {}, .step = hint_step_};
    if (hint_step_ == 2) {
        h.to = m->to;
        h.san = to_san(pos, *m);
    }
    notify([&](GameListener& l) { l.hint_ready(h); });
}

void GameController::offer_draw() {
    if (!my_turn()) return;
    const std::string fen = record_.game.position().fen();
    if (!analysis(fen)) {
        pending_draw_ = true;
        request_analysis(fen, settings_.analysis_time);
        set_state(GameState::CoachAnalysing);
        return;
    }
    answer_draw();
}

void GameController::answer_draw() {
    const SearchResult* a = analysis(record_.game.position().fen());
    const auto score = a ? a->score() : std::nullopt;
    // The analysis is from the side to move's view, which is the player's: flip it for the engine.
    const bool accepted = score && accepts_draw(score->flipped());
    notify([&](GameListener& l) { l.draw_answered(accepted); });
    if (accepted) {
        abandon_engine_work();
        finish({Outcome::Draw, Ending::DrawAgreed});
    }
}

void GameController::tick() { check_flag(); }

bool GameController::check_flag() {
    if (!record_.clock.enabled() || state_ == GameState::Idle || state_ == GameState::GameOver) return false;
    const Color side = record_.clock.active();
    if (!record_.clock.flagged(side)) return false;
    // BEGIN SOLUTION(track7): Flag fall: the side whose time ran out loses, unless the opponent has no mating material (then it's a draw).
    const Color winner = ~side;
    const Outcome outcome = !has_mating_material(record_.game.position(), winner) ? Outcome::Draw
                            : winner == Color::White                              ? Outcome::WhiteWins
                                                                                  : Outcome::BlackWins;
    abandon_engine_work();
    finish({outcome, Ending::Timeout});
    return true;
    // STUB return false;
    // END SOLUTION
}

// ---------------------------------------------------------------------------
// Turn logic
// ---------------------------------------------------------------------------

void GameController::moved() {
    hint_step_ = 0;
    notify([](GameListener& l) { l.position_changed(); });
    request_analysis(record_.game.position().fen(), settings_.analysis_time);
    update_feedback();
}

void GameController::enter_turn() {
    if (finish_if_over()) return;
    if (record_.game.position().side_to_move() == me_) set_state(GameState::PlayerToMove);
    else request_engine_move();
}

bool GameController::finish_if_over() {
    const GameResult r = record_.game.result();
    if (r.outcome == Outcome::Ongoing) return false;
    Ending e = Ending::None;
    switch (r.reason) {
        case EndReason::Checkmate: e = Ending::Checkmate; break;
        case EndReason::Stalemate: e = Ending::Stalemate; break;
        case EndReason::FiftyMoveRule: e = Ending::FiftyMoveRule; break;
        case EndReason::ThreefoldRepetition: e = Ending::ThreefoldRepetition; break;
        case EndReason::InsufficientMaterial: e = Ending::InsufficientMaterial; break;
        case EndReason::None: break;
    }
    if (r.variant != VariantEnd::None) e = Ending::VariantWin;  // track 13
    finish({r.outcome, e, r.variant});
    return true;
}

void GameController::finish(GameEnd e) {
    end_ = e;
    paused_ = false;
    record_.clock.pause();
    set_state(GameState::GameOver);
}

void GameController::request_engine_move() {
    set_state(GameState::EngineThinking);
    const auto& level = levels()[static_cast<std::size_t>(std::clamp(settings_.level, 0, static_cast<int>(levels().size()) - 1))];
    Millis movetime = level.movetime;
    if (record_.clock.enabled()) {  // don't lose on time: spend at most 1/30 of what's left
        const Millis left = record_.clock.remaining(~me_);
        movetime = std::clamp(left / 30, Millis(20), movetime);
    }
    // BEGIN SOLUTION(track7): Ask the player engine for a move. The callback runs on an engine thread: it may only post() the result (with the current generation) to the executor.
    const auto generation = generation_;
    const auto started = clock_source_.now();
    player_.search_async(
        {.fen = record_.game.position().fen(), .movetime = movetime, .multipv = 1, .strength = level.strength,
         .variant = record_.game.position().variant()},
        [this, generation, started](SearchOutcome outcome) {
            executor_.post([this, generation, started, outcome = std::move(outcome)] {
                on_engine_result(generation, started, outcome);
            });
        });
    // END SOLUTION
}

void GameController::on_engine_result(std::uint64_t generation, ClockSource::TimePoint started, const SearchOutcome& outcome) {
    // BEGIN SOLUTION(track7): On the owner thread now. Drop stale results; on error go to Idle (paused); otherwise apply the move, after the minimum delay.
    if (generation != generation_ || state_ != GameState::EngineThinking) return;
    if (!outcome || outcome->bestmove.empty()) {
        error_ = outcome ? std::string("the engine returned no move") : outcome.error();
        record_.clock.pause();
        paused_ = true;
        set_state(GameState::Idle);
        notify([&](GameListener& l) { l.engine_error(error_); });
        return;
    }
    const auto elapsed = std::chrono::duration_cast<Millis>(clock_source_.now() - started);
    const Millis wait = settings_.min_engine_delay - elapsed;
    if (wait <= Millis::zero()) return apply_engine_move(outcome->bestmove);
    executor_.post_after(wait, [this, generation, move = outcome->bestmove] {
        if (generation == generation_ && state_ == GameState::EngineThinking) apply_engine_move(move);
    });
    // END SOLUTION
}

void GameController::apply_engine_move(const std::string& uci) {
    if (check_flag()) return;
    const auto m = parse_uci(record_.game.position(), uci);
    if (!m || !history_.execute(std::make_unique<MoveCommand>(*m), record_)) {
        error_ = "the engine sent an illegal move: " + uci;
        record_.clock.pause();
        paused_ = true;
        set_state(GameState::Idle);
        notify([&](GameListener& l) { l.engine_error(error_); });
        return;
    }
    moved();
    enter_turn();
}

// ---------------------------------------------------------------------------
// Coach
// ---------------------------------------------------------------------------

void GameController::request_analysis(const std::string& fen, Millis time, std::optional<Variant> variant) {
    const Variant v = variant.value_or(game_variant());
    std::string key = analysis_key(fen, v);
    if (analysis_.contains(key) || analysis_requested_.contains(key)) return;
    analysis_requested_.insert(key);
    // Analyses are keyed by FEN, not by game: they stay valid across new games and undo,
    // so unlike engine moves they need no generation check.
    coach_.search_async({.fen = fen, .movetime = time, .multipv = 1, .strength = Strength::full(), .variant = v},
                        [this, key = std::move(key), fen](SearchOutcome outcome) {
                            executor_.post([this, key, fen, outcome = std::move(outcome)] { on_analysis(key, fen, outcome); });
                        });
}

void GameController::on_analysis(const std::string& key, const std::string& fen, const SearchOutcome& outcome) {
    analysis_requested_.erase(key);
    const bool for_current = started_ && key == analysis_key(record_.game.position().fen(), game_variant());
    if (outcome) {
        analysis_[key] = *outcome;
        notify([&](GameListener& l) { l.analysis_ready(fen); });
        update_feedback();
    }
    if (state_ != GameState::CoachAnalysing || !for_current) return;
    const bool hint = std::exchange(pending_hint_, false);
    const bool draw = std::exchange(pending_draw_, false);
    set_state(GameState::PlayerToMove);
    if (!outcome) {
        notify([&](GameListener& l) { l.engine_error("the coach could not analyse: " + outcome.error()); });
        return;
    }
    if (hint) deliver_hint();
    if (draw) answer_draw();
}

void GameController::update_feedback() {
    const auto positions = record_.game.positions();
    const auto moves = record_.game.moves();
    for (std::size_t i = 0; i < record_.notes.size() && i < moves.size(); ++i) {
        PlyNote& note = record_.notes[i];
        const Position& before = positions[i];
        if (note.feedback || before.side_to_move() != me_) continue;  // graded already, or not the player's move
        const SearchResult* pre = analysis(before.fen());
        const SearchResult* post = analysis(positions[i + 1].fen());
        if (!pre || !post) continue;
        const auto pre_score = pre->score();
        const auto post_score = post->score();
        if (!pre_score || !post_score || pre->bestmove.empty()) continue;
        note.feedback = assess_move(*pre_score, *post_score, to_uci(moves[i]) == pre->bestmove);
        const auto best = parse_uci(before, pre->bestmove);
        note.best_san = best ? to_san(before, *best) : pre->bestmove;
        notify([&](GameListener& l) { l.feedback_ready(i); });
    }
}

}  // namespace chess

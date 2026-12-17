/**
 * @file game_controller.cpp
 * @brief GameController: the state machine, the engine's turn, the coach's
 *        analysis and grading, and the strategies of both sides.
 */
#include "app/game_controller.hpp"

#include <algorithm>
#include <cassert>
#include <utility>

#include "app/game_review.hpp"
#include "app/levels.hpp"
#include "core/notation.hpp"

namespace chess {

bool can_transition(GameState from, GameState to) {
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

const SearchResult* GameController::analysis(const std::string& fen) const {
    const auto it = analysis_.find(fen);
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
    pending_draw_ = false;
}

namespace {
// The game since its last capture or pawn move (earlier positions can't repeat),
// for the engine to see repetitions.
void add_history(SearchRequest& request, const Game& game) {
    const auto positions = game.positions();
    const auto moves = game.moves();
    std::size_t from = moves.size();
    while (from > 0 && positions[from].halfmove_clock() > 0) --from;
    if (from == moves.size()) return;
    request.start_fen = positions[from].fen();
    for (std::size_t i = from; i < moves.size(); ++i)
        request.moves.push_back(to_uci(moves[i]));
}
}  // namespace

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

void GameController::reset(const Position& start, const TimeControl& tc, Color me) {
    abandon_engine_work();
    set_state(GameState::Idle);
    record_ = GameRecord{Game(start), {}, ChessClock(tc, clock_source_)};
    history_.clear();
    set_sides(me);
    strategies_ = {};
    end_ = {};
    error_.clear();
    started_ = true;
    paused_ = false;
    reviewing_ = false;
}

void GameController::new_game(const Position& start, Color me) {
    reset(start, settings_.time_control, me);
    record_.clock.start(start.side_to_move());
    moved();
    enter_turn();
}

void GameController::load(const Game& game, Color me) {
    reset(game.start_position(), TimeControl{}, me);
    for (const Move& m : game.moves()) {
        // Not in the history: a loaded move can't be taken back. Who played it isn't
        // recorded, so the side that isn't `me` counts as the engine's.
        MoveCommand c(m, record_.game.position().side_to_move() != me);
        if (!c.execute(record_)) break;
    }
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
    moved();
    enter_turn();
}

bool GameController::play(const Move& m) {
    if (!my_turn() || check_flag()) return false;
    if (!history_.execute(MoveCommand(m), record_)) return false;
    pending_draw_ = false;
    moved();
    enter_turn();
    return true;
}

bool GameController::undo() {
    if (!can_undo()) return false;
    abandon_engine_work();
    history_.undo(record_);
    // Back to a position where a person moves (with both sides on the engine: one move back).
    while (engine_plays(record_.game.position().side_to_move()) && !engine_plays_both() && history_.can_undo())
        history_.undo(record_);
    end_ = {};
    paused_ = false;
    record_.clock.resume();
    moved();
    enter_turn();
    return true;
}

bool GameController::redo() {
    if (!can_redo() || state_ == GameState::GameOver) return false;
    abandon_engine_work();
    history_.redo(record_);
    while (engine_plays(record_.game.position().side_to_move()) && !engine_plays_both() && history_.can_redo())
        history_.redo(record_);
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
    // Playing both sides: the side to move resigns.
    const Color stm = record_.game.position().side_to_move();
    const Color loser = !engine_plays(stm) && !engine_plays(~stm) ? stm : me_;
    finish({loser == Color::White ? Outcome::BlackWins : Outcome::WhiteWins, Ending::Resignation});
}

bool GameController::switch_sides() {
    if (!started_ || reviewing_ || state_ == GameState::GameOver) return false;
    abandon_engine_work();
    me_ = ~me_;
    std::swap(engine_plays_[0], engine_plays_[1]);
    if (paused_) return true;  // resume() picks the right side to move
    enter_turn();
    return true;
}

bool GameController::set_engine_plays(Color side, bool engine) {
    if (!started_ || reviewing_ || state_ == GameState::GameOver) return false;
    if (engine_plays(side) == engine) return true;
    engine_plays_[static_cast<std::size_t>(side)] = engine;
    // With one side left to the person, that side is "me" (board orientation, result messages).
    if (engine_plays(Color::White) != engine_plays(Color::Black)) me_ = engine_plays(Color::White) ? Color::Black : Color::White;
    if (paused_ || side != record_.game.position().side_to_move()) return true;  // the next turn picks it up
    abandon_engine_work();
    enter_turn();
    return true;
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
    // Playing both sides, the other side is you too: agreed at once.
    const bool accepted = !engine_plays(~record_.game.position().side_to_move()) || (score && accepts_draw(score->flipped()));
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
    const Color winner = ~side;
    const Outcome outcome = !has_mating_material(record_.game.position(), winner) ? Outcome::Draw
                            : winner == Color::White                              ? Outcome::WhiteWins
                                                                                  : Outcome::BlackWins;
    abandon_engine_work();
    finish({outcome, Ending::Timeout});
    return true;
}

// ---------------------------------------------------------------------------
// Turn logic
// ---------------------------------------------------------------------------

void GameController::moved() {
    for (auto& st : strategies_)  // taken back to before the strategy was made: forget it
        if (st && st->ply > record_.game.moves().size()) st.reset();
    notify([](GameListener& l) { l.position_changed(); });
    if (!settings_.coach) return;
    request_analysis(record_.game.position().fen(), settings_.analysis_time);
    request_judgement();
    request_plan_analysis();
    update_feedback();
}

void GameController::enter_turn() {
    if (finish_if_over()) return;
    if (!engine_plays(record_.game.position().side_to_move())) set_state(GameState::PlayerToMove);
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
    finish({r.outcome, e});
    return true;
}

void GameController::end_game(GameEnd end) {
    if (!started_ || state_ == GameState::GameOver || end.outcome == Outcome::Ongoing) return;
    abandon_engine_work();
    finish(end);
}

void GameController::finish(GameEnd e) {
    end_ = e;
    paused_ = false;
    record_.clock.pause();
    set_state(GameState::GameOver);
}

void GameController::request_engine_move() {
    set_state(GameState::EngineThinking);
    // A strategy with a Fuzzy goal: wait for the judge first (request_judgement calls back here).
    if (judge_ && strategy_moves().mode == StrategyMode::Judging) {
        request_judgement();
        return;
    }
    const auto& level = levels()[static_cast<std::size_t>(std::clamp(settings_.level, 0, static_cast<int>(levels().size()) - 1))];
    Millis movetime = level.movetime;
    if (record_.clock.enabled()) {  // don't lose on time: spend at most 1/30 of what's left
        const Millis left = record_.clock.remaining(record_.game.position().side_to_move());
        movetime = std::clamp(left / 30, Millis(20), movetime);
    }
    const auto generation = generation_;
    const auto started = clock_source_.now();
    SearchRequest request{.fen = record_.game.position().fen(), .movetime = movetime, .multipv = 1, .strength = level.strength,
                          .searchmoves = to_uci(plan_moves())};
    add_history(request, record_.game);
    player_.search_async(
        std::move(request),
        [this, generation, started](SearchOutcome outcome) {
            executor_.post([this, generation, started, outcome = std::move(outcome)] {
                on_engine_result(generation, started, outcome);
            });
        });
}

void GameController::on_engine_result(std::uint64_t generation, ClockSource::TimePoint started, const SearchOutcome& outcome) {
    if (generation != generation_ || state_ != GameState::EngineThinking) return;
    if (!outcome || outcome->bestmove.empty())
        return engine_failed(outcome ? std::string("the engine returned no move") : outcome.error());
    const auto elapsed = std::chrono::duration_cast<Millis>(clock_source_.now() - started);
    const Millis wait = settings_.min_engine_delay - elapsed;
    if (wait <= Millis::zero()) return apply_engine_move(outcome->bestmove);
    executor_.post_after(wait, [this, generation, move = outcome->bestmove] {
        if (generation == generation_ && state_ == GameState::EngineThinking) apply_engine_move(move);
    });
}

void GameController::apply_engine_move(const std::string& uci) {
    if (check_flag()) return;
    const auto m = parse_uci(record_.game.position(), uci);
    if (!m || !history_.execute(MoveCommand(*m, true), record_)) return engine_failed("the engine sent an illegal move: " + uci);
    moved();
    enter_turn();
}

void GameController::engine_failed(std::string error) {
    error_ = std::move(error);
    record_.clock.pause();
    paused_ = true;
    set_state(GameState::Idle);
    notify([&](GameListener& l) { l.engine_error(error_); });
}

// ---------------------------------------------------------------------------
// Coach
// ---------------------------------------------------------------------------

void GameController::request_analysis(const std::string& fen, Millis time) {
    std::string key = fen;
    if (analysis_.contains(key) || analysis_requested_.contains(key)) return;
    analysis_requested_.insert(key);
    // Analyses are keyed by FEN, not by game: they stay valid across new games and undo,
    // so unlike engine moves they need no generation check.
    // Two lines: the second-best move tells whether the best one was the only good move (Great).
    coach_.search_async({.fen = fen, .movetime = time, .multipv = 2, .strength = Strength::full()},
                        [this, key = std::move(key), fen](SearchOutcome outcome) {
                            executor_.post([this, key, fen, outcome = std::move(outcome)] { on_analysis(key, fen, outcome); });
                        });
}

void GameController::on_analysis(const std::string& key, const std::string& fen, const SearchOutcome& outcome) {
    analysis_requested_.erase(key);
    const bool for_current = started_ && key == record_.game.position().fen();
    if (outcome) {
        analysis_[key] = *outcome;
        notify([&](GameListener& l) { l.analysis_ready(fen); });
        update_feedback();
    }
    if (state_ != GameState::CoachAnalysing || !for_current) return;
    const bool draw = std::exchange(pending_draw_, false);
    set_state(GameState::PlayerToMove);
    if (!outcome) {
        notify([&](GameListener& l) { l.engine_error("the coach could not analyse: " + outcome.error()); });
        return;
    }
    if (draw) answer_draw();
}

// ---------------------------------------------------------------------------
// Plans
// ---------------------------------------------------------------------------

std::vector<std::string> GameController::set_strategy(Strategy s) {
    if (!started_ || reviewing_ || state_ == GameState::GameOver) return {"no game is running"};
    const Position& pos = record_.game.position();
    s.ply = record_.game.moves().size();
    if (auto errors = validate(s, pos); !errors.empty()) return errors;
    const Color side = s.side;
    strategies_[static_cast<std::size_t>(side)] = std::move(s);
    // The engine is already thinking for that side: think again, with the strategy.
    if (state_ == GameState::EngineThinking && pos.side_to_move() == side && !paused_) {
        abandon_engine_work();
        enter_turn();
    }
    request_judgement();
    request_plan_analysis();
    notify([](GameListener& l) { l.plan_changed(); });
    return {};
}

bool GameController::set_goal(Square piece, Square target) {
    const Position& pos = record_.game.position();
    if (piece == NoSquare || pos.at(piece).empty()) return false;
    Strategy s;
    s.side = pos.at(piece).color;
    s.steps.push_back(Step{.label = {}, .rules = {Rule{.kind = RuleKind::Reach, .piece = piece, .square = target}}, .moves = 0});
    return set_strategy(std::move(s)).empty();
}

void GameController::clear_strategy(Color side) {
    if (!std::exchange(strategies_[static_cast<std::size_t>(side)], std::nullopt)) return;
    if (state_ == GameState::EngineThinking && record_.game.position().side_to_move() == side && !paused_) {
        abandon_engine_work();
        enter_turn();
    }
    notify([](GameListener& l) { l.plan_changed(); });
}

std::optional<StrategyState> GameController::strategy_state(Color side) const {
    const auto& s = strategy(side);
    if (!s) return std::nullopt;
    return track_strategy(*s, record_.game.positions(), record_.game.moves());
}

StrategyMoves GameController::strategy_moves() const {
    const Position& pos = record_.game.position();
    const auto& s = strategy(pos.side_to_move());
    if (!s) return {};
    const StrategyState state = track_strategy(*s, record_.game.positions(), record_.game.moves());
    const std::vector<Move>* judged = nullptr;
    if (const std::string key = judge_key(); !key.empty())
        if (const auto it = judged_.find(key); it != judged_.end()) judged = &it->second;
    return chess::strategy_moves(*s, state, pos, judged);
}

std::string GameController::judge_key() const {
    const Position& pos = record_.game.position();
    const auto& s = strategy(pos.side_to_move());
    if (!s) return {};
    const Rule* fuzzy = active_fuzzy(*s, track_strategy(*s, record_.game.positions(), record_.game.moves()));
    if (!fuzzy) return {};
    return pos.fen() + " | " + fuzzy->idea;
}

void GameController::request_judgement() {
    if (!judge_ || !started_ || reviewing_) return;
    std::string key = judge_key();
    if (key.empty() || judged_.contains(key) || judge_requested_.contains(key)) return;
    const Position& pos = record_.game.position();
    const auto& s = *strategy(pos.side_to_move());
    const StrategyState state = track_strategy(s, record_.game.positions(), record_.game.moves());
    const Rule* fuzzy = active_fuzzy(s, state);
    judge_requested_.insert(key);
    judge_->judge_async(pos, fuzzy->idea, constrained_moves(s, state, pos),
                        [this, key = std::move(key)](std::vector<Move> moves) {
                            executor_.post([this, key, moves = std::move(moves)] {
                                judge_requested_.erase(key);
                                judged_[key] = moves;
                                request_plan_analysis();
                                notify([](GameListener& l) { l.plan_changed(); });
                                // The engine was waiting for this answer: now it can move. The key (this
                                // position, this idea) says the answer still fits; not the generation, which
                                // changes when the engine's turn restarts while the judge is still thinking.
                                if (state_ == GameState::EngineThinking && !paused_ && key == judge_key()) request_engine_move();
                            });
                        });
}

std::string GameController::plan_key() const {
    const std::vector<Move> moves = plan_moves();
    if (moves.empty()) return {};
    std::string key = record_.game.position().fen() + " |";
    for (const std::string& m : to_uci(moves)) key += ' ' + m;
    return key;
}

void GameController::request_plan_analysis() {
    if (!started_ || reviewing_) return;
    std::string key = plan_key();
    if (key.empty() || plan_analysis_.contains(key) || plan_requested_.contains(key)) return;
    plan_requested_.insert(key);
    const Position& pos = record_.game.position();
    coach_.search_async({.fen = pos.fen(), .movetime = settings_.analysis_time, .multipv = 1, .strength = Strength::full(),
                         .searchmoves = to_uci(plan_moves())},
                        [this, key = std::move(key)](SearchOutcome outcome) {
                            executor_.post([this, key, outcome = std::move(outcome)] {
                                plan_requested_.erase(key);
                                if (!outcome) return;
                                plan_analysis_[key] = *outcome;
                                notify([](GameListener& l) { l.plan_changed(); });
                            });
                        });
}

std::optional<GameController::PlanAdvice> GameController::plan_advice() const {
    const std::string key = plan_key();
    if (key.empty()) return std::nullopt;
    const auto it = plan_analysis_.find(key);
    const SearchResult* full = analysis(record_.game.position().fen());
    if (it == plan_analysis_.end() || !full) return std::nullopt;
    const auto plan_score = it->second.score();
    const auto best_score = full->score();
    const auto move = parse_uci(record_.game.position(), it->second.bestmove);
    if (!plan_score || !best_score || !move) return std::nullopt;
    const double cost = std::max(0.0, win_chance(to_centipawns(*best_score)) - win_chance(to_centipawns(*plan_score)));
    return PlanAdvice{*move, classify(cost, it->second.bestmove == full->bestmove), cost};
}

void GameController::update_feedback() {
    const auto positions = record_.game.positions();
    const auto moves = record_.game.moves();
    for (std::size_t i = 0; i < record_.notes.size() && i < moves.size(); ++i) {
        PlyNote& note = record_.notes[i];
        const Position& before = positions[i];
        if (note.feedback || note.by_engine) continue;  // graded already, or the engine's move
        const SearchResult* pre = analysis(before.fen());
        const SearchResult* post = analysis(positions[i + 1].fen());
        if (!pre || !post) continue;
        const auto review = review_move(before, moves[i], *pre, *post);
        if (!review) continue;
        note.feedback = review->feedback;
        note.best_san = review->best_san;
        notify([&](GameListener& l) { l.feedback_ready(i); });
    }
}

}  // namespace chess

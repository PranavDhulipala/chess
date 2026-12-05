#include "app/practice.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <fstream>
#include <memory>
#include <sstream>

#include "app/json.hpp"
#include "app/levels.hpp"
#include "core/notation.hpp"
#include "core/position.hpp"

namespace chess {

namespace {

constexpr std::array<int, 7> Points{0, 1, 3, 3, 5, 9, 0};  // by PieceType: None, P, N, B, R, Q, K

int points(PieceType t) { return Points[static_cast<std::size_t>(t)]; }

// Does the piece on `from` attack `to`? (Pseudo-attacks: pins are ignored.)
bool attacks(const Position& pos, Square from, Square to) {
    const Piece p = pos.at(from);
    if (p.empty() || from == to) return false;
    const int df = file_of(to) - file_of(from), dr = rank_of(to) - rank_of(from);
    const int adf = std::abs(df), adr = std::abs(dr);
    switch (p.type) {
        case PieceType::Pawn: return adf == 1 && dr == (p.color == Color::White ? 1 : -1);
        case PieceType::Knight: return (adf == 1 && adr == 2) || (adf == 2 && adr == 1);
        case PieceType::King: return std::max(adf, adr) == 1;
        case PieceType::Bishop:
        case PieceType::Rook:
        case PieceType::Queen: {
            const bool straight = df == 0 || dr == 0, diagonal = adf == adr;
            if ((p.type == PieceType::Bishop && !diagonal) || (p.type == PieceType::Rook && !straight) ||
                (!straight && !diagonal))
                return false;
            const int step_f = (df > 0) - (df < 0), step_r = (dr > 0) - (dr < 0);
            for (Square s = make_square(file_of(from) + step_f, rank_of(from) + step_r); s != to;
                 s = make_square(file_of(s) + step_f, rank_of(s) + step_r))
                if (!pos.at(s).empty()) return false;
            return true;
        }
        case PieceType::None: return false;
    }
    return false;
}

// The piece on `s` can be won: an enemy piece worth less attacks it, or it
// is attacked and not defended.
bool threatened(const Position& pos, Square s) {
    const Piece p = pos.at(s);
    bool attacked = false, defended = false;
    for (Square q = 0; q < 64; ++q) {
        const Piece a = pos.at(q);
        if (a.empty() || !attacks(pos, q, s)) continue;
        if (a.color == p.color) {
            defended = true;
        } else {
            attacked = true;
            if (a.type != PieceType::King && points(a.type) < points(p.type)) return true;
        }
    }
    return attacked && !defended;
}

bool learner_won(const GameResult& g, Color learner) {
    return g.outcome == (learner == Color::White ? Outcome::WhiteWins : Outcome::BlackWins);
}
bool learner_lost(const GameResult& g, Color learner) {
    return g.outcome == (learner == Color::White ? Outcome::BlackWins : Outcome::WhiteWins);
}

int pawns(const Position& pos, Color c) {
    int n = 0;
    for (Square s = 0; s < 64; ++s)
        if (pos.at(s).type == PieceType::Pawn && pos.at(s).color == c) ++n;
    return n;
}

std::string moves_text(int n) { return n == 1 ? "1 move" : std::format("{} moves", n); }

}  // namespace

int material(const Position& pos, Color c) {
    int total = 0;
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (!p.empty() && p.color == c) total += points(p.type);
    }
    for (std::size_t t = 1; t < 6; ++t) total += pos.pocket(c, static_cast<PieceType>(t)) * Points[t];
    return total;
}

bool is_trapped(const Position& pos, Square s) {
    // BEGIN SOLUTION(track13): A piece is trapped if it is threatened now and every legal move it has lands on a square where it is threatened again (unless that move captures something worth as much).
    const Piece p = pos.at(s);
    if (p.empty() || p.type == PieceType::King || p.color != pos.side_to_move()) return false;
    if (!threatened(pos, s)) return false;
    for (const Move& m : pos.legal_moves()) {
        if (m.from != s || m.is_drop()) continue;
        if (!pos.at(m.to).empty() && points(pos.at(m.to).type) >= points(p.type)) return false;  // it sells itself dearly
        Position after = pos;
        after.make_move(m);
        if (after.at(m.to).empty() || !threatened(after, m.to)) return false;  // a safe square
    }
    return true;
    // STUB (void)pos; (void)s;
    // STUB return false;
    // END SOLUTION
}

std::string_view to_string(GoalStatus s) {
    switch (s) {
        case GoalStatus::Pending: return "pending";
        case GoalStatus::Achieved: return "achieved";
        case GoalStatus::Failed: return "failed";
    }
    return "pending";
}

const Goal* Goal::find_line() const {
    if (kind == GoalKind::Line) return this;
    for (const Goal& g : parts)
        if (const Goal* l = g.find_line()) return l;
    return nullptr;
}

std::string Goal::describe() const {
    const std::string within = moves > 0 ? " within " + moves_text(moves) : "";
    switch (kind) {
        case GoalKind::PreventPromotion:
            return moves > 0 ? "Stop the pawn from promoting for " + moves_text(moves) : "Stop the pawn from promoting";
        case GoalKind::TrapPiece: return "Trap or win the piece on " + square_name(square) + within;
        case GoalKind::Checkmate: return "Checkmate" + within;
        case GoalKind::HoldDraw: return moves > 0 ? "Hold the draw for " + moves_text(moves) : "Hold the draw";
        case GoalKind::ConvertWin: return "Win the game" + within;
        case GoalKind::Survive: return "Don't lose for " + moves_text(moves);
        case GoalKind::ReachSquare: {
            const std::string who = piece == PieceType::None ? "a piece" : std::format("your {}", [&] {
                switch (piece) {
                    case PieceType::Pawn: return "pawn";
                    case PieceType::Knight: return "knight";
                    case PieceType::Bishop: return "bishop";
                    case PieceType::Rook: return "rook";
                    case PieceType::Queen: return "queen";
                    default: return "king";
                }
            }());
            return "Get " + who + " to " + square_name(square) + within;
        }
        case GoalKind::WinMaterial: return std::format("Win {} point{} of material", material, material == 1 ? "" : "s") + within;
        case GoalKind::Line: return "Find the moves of the line";
        case GoalKind::AllOf: {
            std::string out;
            for (const Goal& g : parts) {
                if (!out.empty()) out += ", and ";
                out += g.describe();
            }
            return out;
        }
    }
    return {};
}

// ---------------------------------------------------------------------------
// GoalTracker
// ---------------------------------------------------------------------------

GoalTracker::GoalTracker(Goal goal, Color learner, const Position& start) : goal_(std::move(goal)), learner_(learner) {
    tracked_ = goal_.square;
    start_balance_ = material(start, learner_) - material(start, ~learner_);
    for (const Goal& g : goal_.parts) parts_.emplace_back(g, learner, start);
    if (goal_.kind == GoalKind::TrapPiece) {
        const Piece p = tracked_ == NoSquare ? Piece{} : start.at(tracked_);
        if (p.empty() || p.color == learner_) settle(GoalStatus::Failed, "no opponent piece on " + square_name(tracked_));
    }
}

void GoalTracker::settle(GoalStatus s, std::string why) {
    if (status_ != GoalStatus::Pending) return;
    status_ = s;
    reason_ = std::move(why);
}

std::optional<std::string> GoalTracker::next_line_move() const {
    if (goal_.kind == GoalKind::Line)
        return line_step_ < goal_.line.size() ? std::optional(goal_.line[line_step_]) : std::nullopt;
    for (const GoalTracker& p : parts_)
        if (auto m = p.next_line_move()) return m;
    return std::nullopt;
}

void GoalTracker::on_move(const Position& before, const Move& m, const Position& after) {
    on_move(before, m, after, game_result(after));
}

void GoalTracker::on_move(const Position& before, const Move& m, const Position& after, const GameResult& result) {
    if (before.side_to_move() == learner_) ++learner_moves_;
    for (GoalTracker& p : parts_) p.on_move(before, m, after, result);
    if (status_ == GoalStatus::Pending) update(before, m, after, result);
}

void GoalTracker::update(const Position& before, const Move& m, const Position& after, const GameResult& g) {
    const bool learner_moved = before.side_to_move() == learner_;
    const bool over = g.outcome != Outcome::Ongoing;
    const bool won = learner_won(g, learner_), lost = learner_lost(g, learner_);
    const bool promoted = m.flag == MoveFlag::Promotion;

    switch (goal_.kind) {
        case GoalKind::PreventPromotion:
        case GoalKind::HoldDraw:
            if (lost) return settle(GoalStatus::Failed, "you lost");
            if (pawns(after, ~learner_) == 0 && promoted_at_ == NoSquare && !promoted)
                return settle(GoalStatus::Achieved, "no pawns left to promote");
            if (over) return settle(GoalStatus::Achieved, won ? "you won" : "the game is drawn");
            // A new queen that is taken at once doesn't count: wait for the learner's reply.
            if (!learner_moved && promoted) return void(promoted_at_ = m.to);
            if (learner_moved && promoted_at_ != NoSquare) {
                if (m.to != promoted_at_ || m.is_drop()) return settle(GoalStatus::Failed, "the pawn promoted");
                promoted_at_ = NoSquare;  // captured
            }
            if (pawns(after, ~learner_) == 0) return settle(GoalStatus::Achieved, "no pawns left to promote");
            if (!learner_moved && out_of_moves()) return settle(GoalStatus::Achieved, "held for " + moves_text(goal_.moves));
            return;
        case GoalKind::Survive:
            if (lost) return settle(GoalStatus::Failed, "you lost");
            if (over) return settle(GoalStatus::Achieved, won ? "you won" : "the game is drawn");
            if (!learner_moved && out_of_moves()) return settle(GoalStatus::Achieved, "survived " + moves_text(goal_.moves));
            return;
        case GoalKind::Checkmate:
        case GoalKind::ConvertWin: {
            const bool mate = won && g.reason == EndReason::Checkmate;
            if (goal_.kind == GoalKind::Checkmate ? mate : won) return settle(GoalStatus::Achieved, mate ? "checkmate" : "you won");
            if (over) return settle(GoalStatus::Failed, won ? "won, but not by checkmate" : lost ? "you lost" : "the game is drawn");
            if (learner_moved && out_of_moves()) return settle(GoalStatus::Failed, "not done within " + moves_text(goal_.moves));
            return;
        }
        case GoalKind::TrapPiece: {
            // BEGIN SOLUTION(track13): Follow the target piece as the opponent moves it; achieved when the learner captures it (or it is gone, or trapped with the opponent to move); failed on a loss or when the move limit runs out.
            if (!learner_moved) {
                if (m.from == tracked_ && !m.is_drop()) tracked_ = m.to;
                if (lost) return settle(GoalStatus::Failed, "you lost");
                if (over) return settle(GoalStatus::Failed, "the game ended first");
                return;
            }
            const Piece now = after.at(tracked_);
            if (now.empty() || now.color == learner_) return settle(GoalStatus::Achieved, "you won the piece");
            if (won) return settle(GoalStatus::Achieved, "you won the game");
            if (over) return settle(GoalStatus::Failed, "the game ended first");
            if (is_trapped(after, tracked_)) return settle(GoalStatus::Achieved, "the piece is trapped");
            if (out_of_moves()) return settle(GoalStatus::Failed, "the piece got away");
            // END SOLUTION
            return;
        }
        case GoalKind::ReachSquare: {
            const Piece p = after.at(goal_.square);
            if (learner_moved && !p.empty() && p.color == learner_ &&
                (goal_.piece == PieceType::None || p.type == goal_.piece))
                return settle(GoalStatus::Achieved, "you reached " + square_name(goal_.square));
            if (won) return settle(GoalStatus::Achieved, "you won");
            if (over) return settle(GoalStatus::Failed, lost ? "you lost" : "the game is drawn");
            if (learner_moved && out_of_moves()) return settle(GoalStatus::Failed, "not there within " + moves_text(goal_.moves));
            return;
        }
        case GoalKind::WinMaterial: {
            if (won) return settle(GoalStatus::Achieved, "you won");
            if (over) return settle(GoalStatus::Failed, lost ? "you lost" : "the game is drawn");
            if (learner_moved) return;  // wait for the reply
            const int gained = material(after, learner_) - material(after, ~learner_) - start_balance_;
            if (gained >= goal_.material) return settle(GoalStatus::Achieved, std::format("you are {} up", gained));
            if (out_of_moves()) return settle(GoalStatus::Failed, "no material won within " + moves_text(goal_.moves));
            return;
        }
        case GoalKind::Line: {
            if (line_step_ >= goal_.line.size()) return;
            if (to_uci(before, m, before.variant() == Variant::Chess960) != goal_.line[line_step_])
                return settle(GoalStatus::Failed, "not the move of the line");
            if (++line_step_ == goal_.line.size()) settle(GoalStatus::Achieved, won ? "checkmate" : "line complete");
            return;
        }
        case GoalKind::AllOf: {
            bool all = true;
            for (const GoalTracker& p : parts_) {
                if (p.status() == GoalStatus::Failed) return settle(GoalStatus::Failed, p.reason());
                all = all && p.status() == GoalStatus::Achieved;
            }
            if (all) settle(GoalStatus::Achieved, parts_.empty() ? "nothing to do" : parts_.back().reason());
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// scenarios.json
// ---------------------------------------------------------------------------

namespace {

std::optional<PieceType> parse_piece(const std::string& s) {
    if (s.empty() || s == "any") return PieceType::None;
    if (s == "pawn") return PieceType::Pawn;
    if (s == "knight") return PieceType::Knight;
    if (s == "bishop") return PieceType::Bishop;
    if (s == "rook") return PieceType::Rook;
    if (s == "queen") return PieceType::Queen;
    if (s == "king") return PieceType::King;
    return std::nullopt;
}

std::expected<Goal, std::string> parse_goal(const Json& j, int depth = 0) {
    if (depth > 8) return std::unexpected("goals nested too deeply");
    const std::string type = j["type"].string();
    Goal g;
    g.moves = j["moves"].integer(0);
    if (g.moves < 0) return std::unexpected("negative move limit");
    const auto square = [&]() -> std::expected<Square, std::string> {
        const auto s = parse_square(j["square"].string());
        if (!s) return std::unexpected("goal '" + type + "' needs a square");
        return *s;
    };
    if (type == "prevent_promotion") g.kind = GoalKind::PreventPromotion;
    else if (type == "checkmate") g.kind = GoalKind::Checkmate;
    else if (type == "hold_draw") g.kind = GoalKind::HoldDraw;
    else if (type == "convert_win") g.kind = GoalKind::ConvertWin;
    else if (type == "survive") {
        g.kind = GoalKind::Survive;
        if (g.moves == 0) return std::unexpected("survive needs a move count");
    } else if (type == "trap_piece") {
        g.kind = GoalKind::TrapPiece;
        auto s = square();
        if (!s) return std::unexpected(s.error());
        g.square = *s;
    } else if (type == "reach_square") {
        g.kind = GoalKind::ReachSquare;
        auto s = square();
        if (!s) return std::unexpected(s.error());
        g.square = *s;
        const auto p = parse_piece(j["piece"].string());
        if (!p) return std::unexpected("unknown piece '" + j["piece"].string() + "'");
        g.piece = *p;
    } else if (type == "win_material") {
        g.kind = GoalKind::WinMaterial;
        g.material = j["points"].integer(0);
        if (g.material <= 0) return std::unexpected("win_material needs points > 0");
    } else if (type == "line") {
        g.kind = GoalKind::Line;
        for (const Json& m : j["line"].items()) g.line.push_back(m.string());
        if (g.line.empty()) return std::unexpected("a line goal needs moves");
    } else if (type == "all") {
        g.kind = GoalKind::AllOf;
        for (const Json& part : j["of"].items()) {
            auto p = parse_goal(part, depth + 1);
            if (!p) return p;
            g.parts.push_back(std::move(*p));
        }
        if (g.parts.empty()) return std::unexpected("an 'all' goal needs parts");
    } else {
        return std::unexpected("unknown goal type '" + type + "'");
    }
    return g;
}

}  // namespace

std::expected<std::vector<Scenario>, std::string> parse_scenarios(std::string_view json) {
    auto doc = parse_json(json);
    if (!doc) return std::unexpected(doc.error());
    if (!doc->is_array()) return std::unexpected("scenarios: expected an array");
    std::vector<Scenario> out;
    for (const Json& j : doc->items()) {
        Scenario s;
        s.id = j["id"].string();
        s.category = j["category"].string();
        s.name = j["name"].string();
        s.fen = j["fen"].string();
        s.text = j["text"].string();
        s.done = j["done"].string();
        const std::string where = "scenario '" + (s.id.empty() ? s.name : s.id) + "': ";
        if (s.id.empty() || s.name.empty()) return std::unexpected(where + "needs an id and a name");
        if (std::ranges::any_of(out, [&](const Scenario& o) { return o.id == s.id; }))
            return std::unexpected(where + "duplicate id");
        const auto variant = parse_variant(j["variant"].string("chess"));
        if (!variant) return std::unexpected(where + "unknown variant '" + j["variant"].string() + "'");
        s.variant = *variant;
        const std::string learner = j["learner"].string("white");
        if (learner != "white" && learner != "black") return std::unexpected(where + "learner must be white or black");
        s.learner = learner == "black" ? Color::Black : Color::White;
        s.opponent.level = std::clamp(j["opponent"]["level"].integer(11), 1, static_cast<int>(levels().size()));
        s.opponent.movetime = std::chrono::milliseconds(j["opponent"]["movetime"].integer(0));
        auto goal = parse_goal(j["goal"]);
        if (!goal) return std::unexpected(where + goal.error());
        s.goal = std::move(*goal);
        for (const Json& m : j["solution"].items()) s.solution.push_back(m.string());

        auto pos = Position::from_fen(s.fen, s.variant);
        if (!pos) return std::unexpected(where + pos.error());
        if (!s.solution.empty() && pos->side_to_move() == s.learner && !parse_uci(*pos, s.solution.front()))
            return std::unexpected(where + "the solution's first move " + s.solution.front() + " is illegal");
        if (const Goal* line = s.goal.find_line()) {
            Position p = *pos;
            for (const std::string& uci : line->line) {
                const auto m = parse_uci(p, uci);
                if (!m) return std::unexpected(where + "illegal line move " + uci);
                p.make_move(*m);
            }
        }
        out.push_back(std::move(s));
    }
    return out;
}

std::expected<std::vector<Scenario>, std::string> load_scenarios(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected("cannot open " + path);
    std::ostringstream text;
    text << in.rdbuf();
    return parse_scenarios(text.str());
}

// ---------------------------------------------------------------------------
// PracticeController
// ---------------------------------------------------------------------------

PracticeController::PracticeController(IEngine& engine, Executor& executor, std::chrono::milliseconds line_delay)
    : engine_(engine), executor_(executor), line_delay_(line_delay) {}

PracticeController::~PracticeController() = default;

std::expected<void, std::string> PracticeController::start(Scenario s) {
    auto pos = Position::from_fen(s.fen, s.variant);
    if (!pos) return std::unexpected(pos.error());
    if (s.uses_engine() && !engine_.supports(s.variant))
        return std::unexpected(std::format("the opponent engine does not play {}", variant_name(s.variant)));
    ++generation_;
    busy_ = false;
    hint_step_ = 0;
    game_ = Game(*pos);
    tracker_ = GoalTracker(s.goal, s.learner, *pos);
    scenario_ = std::move(s);
    if (pos->side_to_move() != scenario_->learner) opponent_turn();
    changed();
    return {};
}

void PracticeController::retry() {
    if (!scenario_) return;
    Scenario s = *scenario_;
    (void)start(std::move(s));
}

void PracticeController::stop() {
    ++generation_;
    busy_ = false;
    scenario_.reset();
    changed();
}

bool PracticeController::can_move() const {
    return scenario_ && !busy_ && status() == GoalStatus::Pending &&
           game_.position().side_to_move() == scenario_->learner && game_.result().outcome == Outcome::Ongoing;
}

PracticeMoveResult PracticeController::play(const Move& m) {
    PracticeMoveResult r;
    if (!can_move()) return r;
    const Position& pos = game_.position();
    const auto legal = pos.legal_moves();
    if (std::ranges::find(legal, m) == legal.end()) {
        r.verdict = PracticeVerdict::Illegal;
        return r;
    }
    r.san = to_san(pos, m);
    if (const auto expected = tracker_.next_line_move();
        expected && to_uci(pos, m, pos.variant() == Variant::Chess960) != *expected) {
        // A line: a wrong move is not played (the learner tries again), as in lessons.
        r.verdict = PracticeVerdict::WrongMove;
        return r;
    }
    hint_step_ = 0;
    apply(m);
    r.verdict = status() == GoalStatus::Achieved ? PracticeVerdict::Achieved
                : status() == GoalStatus::Failed ? PracticeVerdict::Failed
                                                 : PracticeVerdict::Accepted;
    if (status() == GoalStatus::Pending && game_.result().outcome == Outcome::Ongoing) opponent_turn();
    changed();
    return r;
}

void PracticeController::apply(const Move& m) {
    const Position before = game_.position();
    game_.play(m);
    tracker_.on_move(before, m, game_.position(), game_.result());
    if (status() != GoalStatus::Pending && listener_) listener_->practice_finished(status(), reason());
}

void PracticeController::opponent_turn() {
    busy_ = true;
    const std::uint64_t generation = generation_;
    if (const auto line_move = tracker_.next_line_move()) {
        executor_.post_after(line_delay_, [this, alive = std::weak_ptr(alive_), generation, uci = *line_move] {
            if (!alive.expired() && generation == generation_) opponent_move(uci);
        });
        return;
    }
    // BEGIN SOLUTION(track13): Ask the engine for the opponent's move at the scenario's level, in its variant; the callback runs on an engine thread and may only post the move back (tagged with the generation).
    const Level& level = levels().at(static_cast<std::size_t>(scenario_->opponent.level - 1));
    SearchRequest request{.fen = game_.position().fen(),
                          .movetime = scenario_->opponent.movetime.count() > 0 ? scenario_->opponent.movetime : level.movetime,
                          .multipv = 1,
                          .strength = level.strength,
                          .variant = scenario_->variant};
    Executor& executor = executor_;
    engine_.search_async(std::move(request), [this, &executor, alive = std::weak_ptr(alive_), generation](SearchOutcome outcome) {
        executor.post([this, alive, generation, outcome = std::move(outcome)] {
            if (alive.expired() || generation != generation_) return;  // destroyed, stopped or restarted
            if (!outcome) {
                busy_ = false;
                if (listener_) listener_->practice_error(outcome.error());
                changed();
                return;
            }
            opponent_move(outcome->bestmove);
        });
    });
    // STUB (void)generation;
    // STUB busy_ = false;
    // END SOLUTION
}

void PracticeController::opponent_move(const std::string& uci) {
    busy_ = false;
    const auto m = parse_uci(game_.position(), uci);
    if (!m) {
        if (listener_) listener_->practice_error("the opponent played an illegal move: " + uci);
        changed();
        return;
    }
    apply(*m);
    changed();
}

std::optional<Hint> PracticeController::hint() {
    if (!can_move()) return std::nullopt;
    auto next = tracker_.next_line_move();
    const auto mine = static_cast<std::size_t>(tracker_.learner_moves());
    if (!next && mine < scenario_->solution.size()) next = scenario_->solution[mine];
    if (!next) return std::nullopt;
    const Position& pos = game_.position();
    const auto m = parse_uci(pos, *next);
    if (!m) return std::nullopt;
    hint_step_ = std::min(hint_step_ + 1, 2);
    Hint h{.from = m->from, .to = std::nullopt, .san = {}, .step = hint_step_};
    if (hint_step_ == 2) {
        h.to = m->to;
        h.san = to_san(pos, *m);
    }
    return h;
}

void PracticeController::changed() {
    if (listener_) listener_->practice_changed();
}

}  // namespace chess

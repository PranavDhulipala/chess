/**
 * @file strategy.cpp
 * @brief Strategies: what each goal counts as progress, following a strategy
 *        through a game, validation and plain-words descriptions.
 */
#include "app/strategy.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>

#include "app/plan.hpp"

namespace chess {

namespace {

// Rule::castle values.
constexpr int EitherWing = 0;
constexpr int KingSide = 1;
constexpr int QueenSide = 2;

// A distance cap. A piece that can't reach a square at all counts as this
// far away, so a move that makes it reachable still counts as progress.
constexpr int Far = 8;

int capped(int distance) { return distance < 0 ? Far : std::min(distance, Far); }

// reach_distances() indexed by a square.
int distance_to(const std::array<int, 64>& distances, Square to) { return distances[static_cast<std::size_t>(to)]; }

// --- names, for people ---------------------------------------------------------

std::string type_name(PieceType t, bool plural = false) {
    std::string name(piece_name(t));
    return plural && t != PieceType::None ? name + "s" : name;
}

// "pawns and rooks", "knights, bishops and queens", "any piece".
std::string types_name(PieceTypes types) {
    if (types == AllPieceTypes) return "any piece";
    std::vector<std::string> names;
    for (const PieceType t : {PieceType::Pawn, PieceType::Knight, PieceType::Bishop, PieceType::Rook, PieceType::Queen, PieceType::King})
        if (has_type(types, t)) names.push_back(type_name(t, true));
    if (names.empty()) return "no pieces";
    std::string out = names.front();
    for (std::size_t i = 1; i < names.size(); ++i) out += (i + 1 == names.size() ? " and " : ", ") + names[i];
    return out;
}

std::string name_of(Square s) { return s == NoSquare ? "?" : square_name(s); }

// "the rook on a1" (or "the piece on a1" if the square is empty).
std::string piece_on(const Position& pos, Square s) {
    if (s == NoSquare || pos.at(s).empty()) return "the piece on " + name_of(s);
    return "the " + type_name(pos.at(s).type) + " on " + square_name(s);
}

// --- small board helpers -------------------------------------------------------

// Distance in king moves.
int king_distance(Square a, Square b) { return std::max(std::abs(file_of(a) - file_of(b)), std::abs(rank_of(a) - rank_of(b))); }

// The squares around `centre`, not counting the centre itself (their king stands there).
bool in_area(Square q, Square centre, int radius) { return q != centre && king_distance(q, centre) <= radius; }

PieceType moving_type(const Position& pos, const Move& m) { return pos.at(m.from).type; }

bool is_castle(const Move& m) { return m.flag == MoveFlag::CastleKing || m.flag == MoveFlag::CastleQueen; }

// The squares of `side`'s pieces of `types`.
std::vector<Square> pieces_of(const Position& pos, Color side, PieceTypes types) {
    std::vector<Square> out;
    for (Square q = 0; q < 64; ++q)
        if (!pos.at(q).empty() && pos.at(q).color == side && has_type(types, pos.at(q).type)) out.push_back(q);
    return out;
}

CastlingRights right_for(Color side, bool king_side) {
    if (side == Color::White) return king_side ? WhiteKingSide : WhiteQueenSide;
    return king_side ? BlackKingSide : BlackQueenSide;
}

// Can `side` still castle on that wing (EitherWing: on one of them)?
bool can_still_castle(const Position& pos, Color side, int wing) {
    const bool king_side = wing != QueenSide && (pos.castling_rights() & right_for(side, true));
    const bool queen_side = wing != KingSide && (pos.castling_rights() & right_for(side, false));
    return king_side || queen_side;
}

// --- what each goal counts as progress --------------------------------------------
// Each function gets the side to move's position and returns the legal moves
// that bring the goal closer. Empty: nothing helps right now.

// The fewest moves any of `side`'s hunters needs to reach `target` (capped at Far).
int nearest_hunter(const Position& pos, Color side, PieceTypes hunters, Square target) {
    int best = Far;
    for (const Square h : pieces_of(pos, side, hunters)) best = std::min(best, capped(distance_to(reach_distances(pos, h), target)));
    return best;
}

// Capture: take the target if a hunter can; otherwise bring a hunter closer
// to it, or clear a hunter's way (the nearest hunter is nearer afterwards).
std::vector<Move> capture_progress(const Position& pos, Square target, PieceTypes hunters) {
    const auto legal = pos.legal_moves();
    std::vector<Move> out;
    for (const Move& m : legal)
        if (follow_piece(pos, target, m) == NoSquare && has_type(hunters, moving_type(pos, m))) out.push_back(m);
    if (!out.empty()) return out;

    const Color side = pos.side_to_move();
    const int nearest_before = nearest_hunter(pos, side, hunters, target);
    for (const Move& m : legal) {
        if (follow_piece(pos, target, m) == NoSquare) continue;  // taken by a piece that isn't a hunter: not this goal
        const Position after = pos.after(m);
        bool hunter_closer = false;
        if (has_type(hunters, moving_type(pos, m))) {
            const int before = capped(distance_to(reach_distances(pos, m.from), target));
            const int now = capped(distance_to(reach_distances(after, follow_piece(pos, m.from, m)), target));
            hunter_closer = now < before;
        }
        if (hunter_closer || nearest_hunter(after, side, hunters, target) < nearest_before) out.push_back(m);
    }
    return out;
}

// How far `side`'s pieces of `types` are from the area around `centre`, added
// up over the pieces (0: all of them are there).
int area_score(const Position& pos, Color side, PieceTypes types, Square centre, int radius) {
    int total = 0;
    for (const Square p : pieces_of(pos, side, types)) {
        if (in_area(p, centre, radius)) continue;
        const auto distances = reach_distances(pos, p);
        int best = Far;
        for (Square q = 0; q < 64; ++q)
            if (in_area(q, centre, radius) && distance_to(distances, q) >= 0) best = std::min(best, distance_to(distances, q));
        total += best;
    }
    return total;
}

// Approach: moves that lower the area score. The centre is their piece (it
// can't move on our turn, unless we take it) or a fixed square.
std::vector<Move> approach_progress(const Position& pos, const Rule& r, Square centre) {
    const Color side = pos.side_to_move();
    const int before = area_score(pos, side, r.types, centre, r.radius);
    std::vector<Move> out;
    for (const Move& m : pos.legal_moves()) {
        const Square centre_after = r.piece != NoSquare ? follow_piece(pos, centre, m) : centre;
        if (centre_after == NoSquare) continue;
        if (area_score(pos.after(m), side, r.types, centre_after, r.radius) < before) out.push_back(m);
    }
    return out;
}

// Our own pieces' moves off the back-rank squares between the king and the
// rook of that wing (castling needs them empty).
std::vector<Move> clearing_moves(const Position& pos, const std::vector<Move>& legal, bool king_side) {
    const Color side = pos.side_to_move();
    const CastlingRights right = right_for(side, king_side);
    const Square king = pos.king_square(side);
    const Square rook = make_square(king_side ? 7 : 0, side == Color::White ? 0 : 7);
    std::vector<Move> out;
    if (!(pos.castling_rights() & right) || king == NoSquare) return out;
    // The squares that must be empty run from the king to the rook.
    const int lo = std::min({file_of(king), file_of(rook), king_side ? 5 : 2});
    const int hi = std::max({file_of(king), file_of(rook), king_side ? 6 : 3});
    for (const Move& m : legal) {
        if (rank_of(m.from) != rank_of(king) || m.from == king || m.from == rook) continue;
        if (file_of(m.from) >= lo && file_of(m.from) <= hi) out.push_back(m);
    }
    return out;
}

// Castle: castle if we can; otherwise move pieces out of the way.
std::vector<Move> castle_progress(const Position& pos, int wing) {
    const auto legal = pos.legal_moves();
    std::vector<Move> out;
    for (const Move& m : legal) {
        const bool king_side_ok = m.flag == MoveFlag::CastleKing && wing != QueenSide;
        const bool queen_side_ok = m.flag == MoveFlag::CastleQueen && wing != KingSide;
        if (king_side_ok || queen_side_ok) out.push_back(m);
    }
    if (!out.empty()) return out;
    for (const bool king_side : {true, false}) {
        if ((king_side && wing == QueenSide) || (!king_side && wing == KingSide)) continue;
        for (const Move& m : clearing_moves(pos, legal, king_side))
            if (std::ranges::find(out, m) == out.end()) out.push_back(m);
    }
    return out;
}

// The progress moves of one active goal. A Fuzzy goal's moves are the
// judge's answer; without one yet, `waiting_for_judge` is set.
std::vector<Move> goal_progress(const Rule& r, Square piece_now, const Position& pos, const std::vector<Move>* judged, bool& waiting_for_judge) {
    switch (r.kind) {
        case RuleKind::Reach: return moves_toward(pos, piece_now, r.square);
        case RuleKind::Capture: return capture_progress(pos, piece_now, r.types);
        case RuleKind::Approach: return approach_progress(pos, r, r.piece != NoSquare ? piece_now : r.square);
        case RuleKind::Castle: return castle_progress(pos, r.castle);
        case RuleKind::Fuzzy:
            if (judged) return *judged;
            waiting_for_judge = true;
            return {};
        case RuleKind::Keep:
        case RuleKind::Only: return {};  // constraints, not goals
    }
    return {};
}

// --- following the strategy through the game ------------------------------------

// Where each rule's piece is now, as the game is replayed.
struct PieceTracker {
    std::vector<Square> always;                // per `always` rule
    std::vector<std::vector<Square>> steps;    // per step, per rule
    std::vector<std::vector<bool>> reached;    // Reach rules: the piece got there at some point
    int castled = 0;                           // KingSide or QueenSide once we castled

    explicit PieceTracker(const Strategy& s) {
        for (const Rule& r : s.always) always.push_back(r.piece);
        for (const Step& step : s.steps) {
            std::vector<Square> squares;
            for (const Rule& r : step.rules) squares.push_back(r.piece);
            steps.push_back(std::move(squares));
            reached.emplace_back(step.rules.size(), false);
        }
    }
};

// Where a rule stands, given where its piece is now (`piece_now`; NoSquare:
// captured) and the position now.
RuleStatus rule_status(const Rule& r, Square piece_now, bool reached, int castled, const Position& pos, Color side) {
    switch (r.kind) {
        case RuleKind::Reach:
            if (reached) return RuleStatus::Done;
            return piece_now == NoSquare ? RuleStatus::Failed : RuleStatus::Active;
        case RuleKind::Capture:
            return piece_now == NoSquare ? RuleStatus::Done : RuleStatus::Active;
        case RuleKind::Approach: {
            const Square centre = r.piece != NoSquare ? piece_now : r.square;
            if (centre == NoSquare) return RuleStatus::Failed;  // their piece is gone
            int there = 0;
            for (const Square p : pieces_of(pos, side, r.types))
                if (in_area(p, centre, r.radius)) ++there;
            return there >= r.count ? RuleStatus::Done : RuleStatus::Active;
        }
        case RuleKind::Castle:
            if (castled != 0 && (r.castle == EitherWing || castled == r.castle)) return RuleStatus::Done;
            return can_still_castle(pos, side, r.castle) ? RuleStatus::Active : RuleStatus::Failed;
        case RuleKind::Fuzzy:
            return RuleStatus::Active;  // only its number of moves ends it
        case RuleKind::Keep:
        case RuleKind::Only:
            return RuleStatus::Done;  // constraints: nothing to finish
    }
    return RuleStatus::Active;
}

std::vector<RuleStatus> step_status(const Strategy& s, const PieceTracker& t, std::size_t step, const Position& pos) {
    std::vector<RuleStatus> out;
    const auto& rules = s.steps[step].rules;
    for (std::size_t i = 0; i < rules.size(); ++i)
        out.push_back(rule_status(rules[i], t.steps[step][i], t.reached[step][i], t.castled, pos, s.side));
    return out;
}

// A step is over after its number of moves, or when it has goals and none
// of them is still active. (A step of constraints only lasts its moves.)
bool step_done(const Strategy& s, const PieceTracker& t, std::size_t step, int step_moves, const Position& pos) {
    const Step& current = s.steps[step];
    if (current.moves > 0 && step_moves >= current.moves) return true;
    const auto status = step_status(s, t, step, pos);
    bool any_goal = false;
    for (std::size_t i = 0; i < current.rules.size(); ++i) {
        if (!is_goal(current.rules[i].kind)) continue;
        any_goal = true;
        if (status[i] == RuleStatus::Active) return false;
    }
    return any_goal;
}

// Does `m` keep the constraint `r`, whose piece stands on `piece_now`?
bool keeps(const Rule& r, Square piece_now, const Position& pos, const Move& m) {
    switch (r.kind) {
        case RuleKind::Keep:
            return piece_now == NoSquare || follow_piece(pos, piece_now, m) == piece_now;
        case RuleKind::Only:
            // Castling moves a king and a rook: either kind being allowed is enough.
            if (is_castle(m)) return has_type(r.types, PieceType::King) || has_type(r.types, PieceType::Rook);
            return has_type(r.types, moving_type(pos, m));
        default:
            return true;  // goals don't forbid anything
    }
}

// --- checking a strategy against the board ----------------------------------------

// What's wrong with a Reach rule ("" if nothing): the piece must be ours,
// and able to get there at all.
std::string reach_problem(const Rule& r, const Position& pos, Color side) {
    const Square from = r.piece, to = r.square;
    if (from == NoSquare || pos.at(from).empty() || pos.at(from).color != side)
        return std::format("{} has no piece on {}", color_name(side), name_of(from));
    if (to == NoSquare) return "Reach needs a target square";
    if (to == from) return std::format("{} is already on {}", piece_on(pos, from), square_name(to));
    const PieceType type = pos.at(from).type;
    const bool same_colour = (file_of(from) + rank_of(from)) % 2 == (file_of(to) + rank_of(to)) % 2;
    if (type == PieceType::Bishop && !same_colour)
        return std::format("{} can never reach {}: bishops keep their square colour", piece_on(pos, from), square_name(to));
    if (type == PieceType::Pawn) {
        const int ahead = side == Color::White ? rank_of(to) - rank_of(from) : rank_of(from) - rank_of(to);
        if (ahead <= 0) return std::format("{} can't reach {}: pawns only move forward", piece_on(pos, from), square_name(to));
        if (std::abs(file_of(to) - file_of(from)) > ahead)
            return std::format("{} can't reach {}: a pawn changes file only by capturing, one file per move", piece_on(pos, from),
                               square_name(to));
    }
    return "";
}

// What's wrong with one rule on this board ("" if nothing).
std::string rule_problem(const Rule& r, const Position& pos, Color side) {
    const Color them = ~side;
    const auto ours = [&](Square q) { return q != NoSquare && !pos.at(q).empty() && pos.at(q).color == side; };
    const auto theirs = [&](Square q) { return q != NoSquare && !pos.at(q).empty() && pos.at(q).color == them; };
    switch (r.kind) {
        case RuleKind::Reach:
            return reach_problem(r, pos, side);
        case RuleKind::Capture:
            if (!theirs(r.piece)) return std::format("{} has no piece on {} to capture", color_name(them), name_of(r.piece));
            if (pos.at(r.piece).type == PieceType::King) return "the king can't be captured: use Approach on it to attack it";
            if ((r.types & AllPieceTypes) == 0) return "Capture needs at least one kind of piece to hunt with";
            return "";
        case RuleKind::Approach:
            if (r.piece != NoSquare && !theirs(r.piece)) return std::format("the other side has no piece on {}", square_name(r.piece));
            if (r.piece == NoSquare && r.square == NoSquare) return "Approach needs a square or one of their pieces to go near";
            if (r.radius < 1 || r.radius > 3) return "Approach's radius must be 1 to 3";
            if (r.count < 1 || r.count > 8) return "Approach's count must be 1 to 8";
            if (pieces_of(pos, side, r.types).empty()) return std::format("{} has no {} to bring", color_name(side), types_name(r.types));
            return "";
        case RuleKind::Castle:
            if (r.castle < EitherWing || r.castle > QueenSide) return "Castle's side must be 0 (either), 1 (king side) or 2 (queen side)";
            if (!can_still_castle(pos, side, r.castle))
                return std::format("{} can't castle {} any more", color_name(side),
                                   r.castle == KingSide ? "king side" : r.castle == QueenSide ? "queen side" : "at all");
            return "";
        case RuleKind::Fuzzy:
            return r.idea.empty() ? "Fuzzy needs the idea, in words" : "";
        case RuleKind::Keep:
            return ours(r.piece) ? "" : std::format("{} has no piece on {}", color_name(side), name_of(r.piece));
        case RuleKind::Only:
            return (r.types & AllPieceTypes) == 0 ? "Only needs at least one kind of piece that may move" : "";
    }
    return "";
}

// Goals of a step that need a piece its "only" rules (the whole strategy's
// and the step's) don't let move: "castle, but only pawns may move".
void check_only_conflicts(const Strategy& s, std::size_t step, const Position& pos, std::vector<std::string>& errors) {
    PieceTypes allowed = AllPieceTypes;
    for (const Rule& r : s.always)
        if (r.kind == RuleKind::Only) allowed &= r.types;
    for (const Rule& r : s.steps[step].rules)
        if (r.kind == RuleKind::Only) allowed &= r.types;
    if (allowed == AllPieceTypes) return;

    const std::string only = std::format("only {} may move", types_name(allowed));
    const auto& rules = s.steps[step].rules;
    for (std::size_t j = 0; j < rules.size(); ++j) {
        const Rule& r = rules[j];
        const std::string at = std::format("step {} rule {}", step + 1, j + 1);
        const bool ours = r.piece != NoSquare && !pos.at(r.piece).empty() && pos.at(r.piece).color == s.side;
        if (r.kind == RuleKind::Reach && ours && !has_type(allowed, pos.at(r.piece).type))
            errors.push_back(std::format("{}: getting {} to {} moves it, but {}", at, piece_on(pos, r.piece), square_name(r.square), only));
        if (r.kind == RuleKind::Castle && (!has_type(allowed, PieceType::King) || !has_type(allowed, PieceType::Rook)))
            errors.push_back(std::format("{}: castling moves the king and a rook, but {}", at, only));
        if ((r.kind == RuleKind::Capture || r.kind == RuleKind::Approach) && (r.types & allowed) == 0)
            errors.push_back(std::format("{}: it uses {}, but {}", at, types_name(r.types), only));
    }
}

}  // namespace

// ---------------------------------------------------------------------------

std::vector<std::string> validate(const Strategy& s, const Position& pos) {
    std::vector<std::string> errors;
    const auto check = [&](const Rule& r, const std::string& where) {
        if (const std::string problem = rule_problem(r, pos, s.side); !problem.empty()) errors.push_back(where + ": " + problem);
    };

    if (s.steps.empty() && s.always.empty()) errors.emplace_back("the strategy has no steps");
    for (std::size_t i = 0; i < s.always.size(); ++i) {
        const std::string where = std::format("always rule {}", i + 1);
        if (is_goal(s.always[i].kind)) errors.push_back(where + ": only Keep and Only rules can hold for the whole strategy");
        else check(s.always[i], where);
    }
    for (std::size_t i = 0; i < s.steps.size(); ++i) {
        const Step& step = s.steps[i];
        const std::string where = std::format("step {}", i + 1);
        if (step.moves < 0) errors.push_back(where + ": moves can't be negative");
        const bool any_goal = std::ranges::any_of(step.rules, [](const Rule& r) { return is_goal(r.kind); });
        if (!any_goal && step.moves == 0) errors.push_back(where + ": it has no goal, so it needs a number of moves to last");
        for (std::size_t j = 0; j < step.rules.size(); ++j) check(step.rules[j], std::format("{} rule {}", where, j + 1));
        check_only_conflicts(s, i, pos, errors);
    }
    return errors;
}

std::string describe(const Rule& r, const Position& pos) {
    // "their queen on d8": piece_on() without its "the ".
    const auto their = [&](Square q) { return "their " + piece_on(pos, q).substr(4); };
    switch (r.kind) {
        case RuleKind::Reach:
            return std::format("get {} to {}", piece_on(pos, r.piece), name_of(r.square));
        case RuleKind::Capture:
            return std::format("capture {}{}", their(r.piece), r.types == AllPieceTypes ? "" : " with " + types_name(r.types));
        case RuleKind::Approach: {
            const std::string where = r.piece != NoSquare ? their(r.piece) : square_name(r.square);
            // Every kind of piece (or every one but pawns and the king): just "pieces".
            const bool any_pieces = (r.types & PiecesNotPawns) == PiecesNotPawns;
            const std::string who = any_pieces ? (r.count == 1 ? "piece" : "pieces") : types_name(r.types);
            return std::format("bring {} {} within {} square{} of {}", r.count, who, r.radius, r.radius == 1 ? "" : "s", where);
        }
        case RuleKind::Castle:
            return r.castle == KingSide ? "castle king side" : r.castle == QueenSide ? "castle queen side" : "castle";
        case RuleKind::Fuzzy:
            return std::format("play moves that fit \"{}\" (judged move by move)", r.idea);
        case RuleKind::Keep:
            return std::format("never move {}", piece_on(pos, r.piece));
        case RuleKind::Only:
            return std::format("move only {}", types_name(r.types));
    }
    return {};
}

std::string describe(const Strategy& s, const Position& pos) {
    const auto capitalised = [](std::string t) {
        if (!t.empty() && t[0] >= 'a' && t[0] <= 'z') t[0] = static_cast<char>(t[0] - 'a' + 'A');
        return t;
    };
    std::string out;
    for (const Rule& r : s.always) out += "Throughout: " + describe(r, pos) + ".\n";
    for (std::size_t i = 0; i < s.steps.size(); ++i) {
        const Step& step = s.steps[i];
        std::string rules;
        for (const Rule& r : step.rules) rules += (rules.empty() ? "" : "; ") + describe(r, pos);
        const std::string label = step.label.empty() ? "" : step.label + ": ";
        const std::string limit = step.moves > 0 ? std::format(" (for at most {} move{})", step.moves, step.moves == 1 ? "" : "s") : "";
        out += std::format("{}. {}{}{}.\n", i + 1, label, capitalised(rules), limit);
    }
    return out;
}

StrategyState track_strategy(const Strategy& s, std::span<const Position> positions, std::span<const Move> moves) {
    StrategyState state;
    if (s.ply >= positions.size()) return state;
    PieceTracker t(s);
    std::size_t step = 0;
    int step_moves = 0;
    // Several steps can be over at once (a step whose goals are already done).
    const auto move_on = [&](const Position& pos) {
        while (step < s.steps.size() && step_done(s, t, step, step_moves, pos)) {
            ++step;
            step_moves = 0;
        }
    };
    const std::size_t end = std::min(moves.size(), positions.size() - 1);

    for (std::size_t i = s.ply; i < end; ++i) {
        const Position& before = positions[i];
        move_on(before);
        const Move& m = moves[i];
        const bool ours = before.side_to_move() == s.side;
        if (ours && is_castle(m) && t.castled == 0) t.castled = m.flag == MoveFlag::CastleKing ? KingSide : QueenSide;
        for (Square& q : t.always) q = follow_piece(before, q, m);
        // Every step's pieces, not just the current one's: later steps name
        // pieces by where they stood when the strategy was made.
        for (std::size_t k = 0; k < s.steps.size(); ++k)
            for (std::size_t j = 0; j < s.steps[k].rules.size(); ++j) {
                Square& q = t.steps[k][j];
                q = follow_piece(before, q, m);
                const Rule& r = s.steps[k].rules[j];
                if (r.kind == RuleKind::Reach && q != NoSquare && q == r.square) t.reached[k][j] = true;
            }
        if (ours && step < s.steps.size()) ++step_moves;
    }
    move_on(positions[end]);

    state.step = step;
    state.step_moves = step_moves;
    state.always_squares = t.always;
    if (step < s.steps.size()) {
        state.squares = t.steps[step];
        state.status = step_status(s, t, step, positions[end]);
    }
    return state;
}

std::vector<Move> constrained_moves(const Strategy& s, const StrategyState& state, const Position& pos) {
    const auto square_at = [](const std::vector<Square>& squares, std::size_t i) { return i < squares.size() ? squares[i] : NoSquare; };
    const auto keeps_all = [&](const Move& m) {
        for (std::size_t i = 0; i < s.always.size(); ++i)
            if (!keeps(s.always[i], square_at(state.always_squares, i), pos, m)) return false;
        if (state.finished(s)) return true;
        const auto& rules = s.steps[state.step].rules;
        for (std::size_t i = 0; i < rules.size(); ++i)
            if (!keeps(rules[i], square_at(state.squares, i), pos, m)) return false;
        return true;
    };
    std::vector<Move> out;
    for (const Move& m : pos.legal_moves())
        if (keeps_all(m)) out.push_back(m);
    return out;
}

const Rule* active_fuzzy(const Strategy& s, const StrategyState& state) {
    if (state.finished(s)) return nullptr;
    const auto& rules = s.steps[state.step].rules;
    for (std::size_t i = 0; i < rules.size(); ++i)
        if (rules[i].kind == RuleKind::Fuzzy && i < state.status.size() && state.status[i] == RuleStatus::Active) return &rules[i];
    return nullptr;
}

StrategyMoves strategy_moves(const Strategy& s, const StrategyState& state, const Position& pos, const std::vector<Move>* judged) {
    if (pos.side_to_move() != s.side || (state.finished(s) && s.always.empty())) return {};
    const std::size_t legal_count = pos.legal_moves().size();
    // Every legal move allowed: say so with an empty list (no searchmoves).
    const auto result = [&](StrategyMode mode, std::vector<Move> moves) {
        if (moves.size() == legal_count) moves.clear();
        return StrategyMoves{mode, std::move(moves)};
    };

    const std::vector<Move> allowed = constrained_moves(s, state, pos);
    if (allowed.empty()) return {StrategyMode::Broken, {}};
    if (state.finished(s)) return result(StrategyMode::Following, allowed);  // the steps are done; "always" still holds

    const auto& rules = s.steps[state.step].rules;
    std::vector<Move> progress;
    bool any_goal = false;
    bool waiting_for_judge = false;
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const Rule& r = rules[i];
        if (!is_goal(r.kind) || i >= state.status.size() || state.status[i] != RuleStatus::Active) continue;
        any_goal = true;
        const Square piece_now = i < state.squares.size() ? state.squares[i] : NoSquare;
        const auto some = goal_progress(r, piece_now, pos, judged, waiting_for_judge);
        progress.insert(progress.end(), some.begin(), some.end());
    }
    if (waiting_for_judge) return result(StrategyMode::Judging, allowed);
    if (!any_goal) return result(StrategyMode::Following, allowed);  // a step of constraints only

    std::vector<Move> follow;
    for (const Move& m : allowed)
        if (std::ranges::find(progress, m) != progress.end()) follow.push_back(m);
    if (follow.empty()) return result(StrategyMode::Stuck, allowed);
    return result(StrategyMode::Following, follow);
}

}  // namespace chess

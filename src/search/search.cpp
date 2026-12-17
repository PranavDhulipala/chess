/**
 * @file search.cpp
 * @brief The search workers (alpha-beta, quiescence, move ordering, pruning)
 *        and Search::go(), which runs them in parallel.
 */
#include "search/search.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <cstdlib>
#include <thread>
#include <utility>

namespace chess::search {

namespace {

using Clock = std::chrono::steady_clock;

// Moves from the TT carry no flag (see tt.cpp), so compare what identifies a move.
constexpr bool same_move(const Move& a, const Move& b) {
    return a.from == b.from && a.to == b.to && a.promotion == b.promotion;
}

// Keeps the moves that are (keep) or aren't (!keep) in `list`, in place:
// "go searchmoves" keeps the allowed root moves; MultiPV drops the ones
// earlier lines of this iteration already chose.
void filter(MoveList& moves, std::span<const Move> list, bool keep) {
    std::size_t kept = 0;
    for (std::size_t i = 0; i < moves.size(); ++i)
        if (std::ranges::any_of(list, [&](const Move& m) { return same_move(m, moves[i]); }) == keep) moves[kept++] = moves[i];
    moves.resize_down(kept);
}

// Rough piece values for move ordering only (P N B R Q K).
constexpr int order_value(PieceType t) {
    constexpr std::array<int, 7> v{0, 1, 3, 3, 5, 9, 20};
    return v[static_cast<std::size_t>(std::to_underlying(t))];
}

// Move-ordering score bands: each band always sorts before the next.
constexpr int TTMoveScore = 1 << 30;
constexpr int CaptureScore = 1 << 28;
constexpr int KillerScore = 1 << 27;
constexpr int BadPromotionScore = -(1 << 20);
constexpr int MaxHistory = 16'384;  // history scores stay within ±MaxHistory

// Late-move reductions: R(depth, move number) = 0.75 + ln(depth)·ln(moves)/2.25,
// the classic log-log formula: reduce more the deeper we are and the later the move.
struct ReductionTable {
    std::array<std::array<int, 64>, 64> r{};
    ReductionTable() {
        for (std::size_t d = 1; d < 64; ++d)
            for (std::size_t m = 1; m < 64; ++m)
                r[d][m] = static_cast<int>(0.75 + std::log(static_cast<double>(d)) * std::log(static_cast<double>(m)) / 2.25);
    }
};
const ReductionTable& reductions() {
    static const ReductionTable table;
    return table;
}

bool has_non_pawn_material(const Position& pos, Color c) {
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (p.color == c && p.type != PieceType::None && p.type != PieceType::Pawn && p.type != PieceType::King)
            return true;
    }
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// Worker: one search thread. Everything here is private to its thread except
// `nodes_` (read by the main thread for reports) and the shared Search parts:
// the TT (lock-free) and the stop flag (atomic).
// ---------------------------------------------------------------------------
class Worker {
public:
    Worker(Search& owner, int id) : owner_(owner), id_(id), eval_(owner.evaluator_->clone()) {}

    void clear() {
        for (auto& k : killers_) k = {Move{}, Move{}};
        for (auto& side : history_)
            for (auto& from : side) from.fill(0);
    }

    void setup(const Position& root, std::span<const std::uint64_t> history, const Limits& limits,
               Clock::time_point start, Millis budget, std::stop_token cancel) {
        pos_ = root;
        keys_.clear();
        keys_.reserve(history.size() + MaxPly + 2);
        keys_.assign(history.begin(), history.end());
        keys_.push_back(root.hash());
        eval_->reset(root);
        limits_ = limits;
        start_ = start;
        budget_ = budget;
        cancel_ = std::move(cancel);
        nodes_.store(0, std::memory_order_relaxed);
        completed_depth_ = 0;
        lines_.clear();
        excluded_.clear();
    }

    void run();

    int completed_depth() const { return completed_depth_; }
    const std::vector<Line>& lines() const { return lines_; }  // of the deepest finished iteration
    std::uint64_t nodes() const { return nodes_.load(std::memory_order_relaxed); }

private:
    std::vector<Line> search_lines(int depth);
    int negamax(int alpha, int beta, int depth, int ply, bool null_allowed);
    int qsearch(int alpha, int beta, int ply);
    void score_moves(const MoveList& moves, std::array<int, MoveList::Capacity>& scores, const Move& tt_move, int ply) const;
    void update_quiet_stats(const Move& best, std::span<const Move> tried, int depth, int ply);

    // Make/unmake keep the position, the repetition keys and the evaluator
    // (NNUE accumulators) in step. The evaluator hears of a move first.
    UndoInfo make_move(const Move& m) {
        eval_->push(pos_, m);
        const UndoInfo undo = pos_.do_move(m);
        keys_.push_back(pos_.hash());
        return undo;
    }
    void unmake_move(const Move& m, const UndoInfo& undo) {
        keys_.pop_back();
        pos_.undo_move(m, undo);
        eval_->pop();
    }
    UndoInfo make_null_move() {
        eval_->push_null();
        const UndoInfo undo = pos_.do_null_move();
        keys_.push_back(pos_.hash());
        return undo;
    }
    void unmake_null_move(const UndoInfo& undo) {
        keys_.pop_back();
        pos_.undo_null_move(undo);
        eval_->pop();
    }

    // Counts a node; on the main thread, checks the clock now and then.
    void count_node() {
        const auto n = nodes_.load(std::memory_order_relaxed) + 1;
        nodes_.store(n, std::memory_order_relaxed);  // only this thread writes: no RMW needed
        if (id_ == 0 && (n & 2047) == 0) check_limits();
    }
    void check_limits();
    // The main thread never stops before depth 1 is complete: it must have a move.
    bool stopped() const {
        return (id_ != 0 || completed_depth_ >= 1) && owner_.stop_.load(std::memory_order_relaxed);
    }
    bool is_repetition() const {
        const auto n = static_cast<int>(keys_.size());
        const int limit = std::min(pos_.halfmove_clock(), n - 1);
        for (int i = 4; i <= limit; i += 2)
            if (keys_[static_cast<std::size_t>(n - 1 - i)] == keys_.back()) return true;
        return false;
    }
    Millis elapsed() const { return std::chrono::duration_cast<Millis>(Clock::now() - start_); }
    void update_pv(int ply, const Move& m) {
        auto& line = pv_[static_cast<std::size_t>(ply)];
        const auto& child = pv_[static_cast<std::size_t>(ply) + 1];
        line[static_cast<std::size_t>(ply)] = m;
        const int child_len = pv_len_[static_cast<std::size_t>(ply) + 1];
        for (int i = ply + 1; i < child_len; ++i) line[static_cast<std::size_t>(i)] = child[static_cast<std::size_t>(i)];
        pv_len_[static_cast<std::size_t>(ply)] = std::max(child_len, ply + 1);
    }
    const Features& features() const { return owner_.options_.features; }

    Search& owner_;
    int id_;
    std::unique_ptr<Evaluator> eval_;

    Position pos_;
    std::vector<std::uint64_t> keys_;  // game history + root + current path (for repetitions)
    Limits limits_;
    Clock::time_point start_;
    Millis budget_ = Millis::max();  // stop thinking after this long
    std::stop_token cancel_;

    std::atomic<std::uint64_t> nodes_{0};
    int completed_depth_ = 0;
    std::vector<Line> lines_;      // the deepest finished iteration's lines, best first
    std::vector<Move> excluded_;   // MultiPV: root moves the current iteration's earlier lines took

    std::array<std::array<Move, 2>, MaxPly + 1> killers_{};
    std::array<std::array<std::array<int, 64>, 64>, 2> history_{};  // [side][from][to]
    std::array<std::array<Move, MaxPly + 1>, MaxPly + 1> pv_{};      // triangular PV table
    std::array<int, MaxPly + 2> pv_len_{};
};

void Worker::check_limits() {
    if (cancel_.stop_requested()) owner_.stop();
    if (limits_.nodes > 0) {
        std::uint64_t total = 0;
        for (const auto& w : owner_.workers_) total += w->nodes();
        if (total >= limits_.nodes) owner_.stop();
    }
    if (elapsed() >= budget_) owner_.stop();
}

void Worker::score_moves(const MoveList& moves, std::array<int, MoveList::Capacity>& scores, const Move& tt_move,
                         int ply) const {
    const auto side = static_cast<std::size_t>(pos_.side_to_move());
    const auto& killers = killers_[static_cast<std::size_t>(ply)];
    for (std::size_t i = 0; i < moves.size(); ++i) {
        const Move& m = moves[i];
        int& s = scores[i];
        const bool capture = pos_.is_capture(m);
        if (same_move(m, tt_move)) {
            s = TTMoveScore;
        } else if (capture || (m.flag == MoveFlag::Promotion && m.promotion == PieceType::Queen)) {
            const PieceType victim = m.flag == MoveFlag::EnPassant ? PieceType::Pawn : pos_.at(m.to).type;
            s = CaptureScore;
            if (features().mvv_lva) s += order_value(victim) * 64 - order_value(pos_.at(m.from).type);
            if (m.flag == MoveFlag::Promotion) s += order_value(m.promotion) * 64;
        } else if (m.flag == MoveFlag::Promotion) {
            s = BadPromotionScore;
        } else if (features().killers && same_move(m, killers[0])) {
            s = KillerScore;
        } else if (features().killers && same_move(m, killers[1])) {
            s = KillerScore - 1;
        } else {
            s = features().history ? history_[side][static_cast<std::size_t>(m.from)][static_cast<std::size_t>(m.to)] : 0;
        }
    }
}

// Moves are sorted lazily: pick the best remaining one each time. After a
// cutoff (usually within the first few moves) the rest are never sorted.
static void pick_best(MoveList& moves, std::array<int, MoveList::Capacity>& scores, std::size_t from) {
    std::size_t best = from;
    for (std::size_t j = from + 1; j < moves.size(); ++j)
        if (scores[j] > scores[best]) best = j;
    std::swap(moves[from], moves[best]);
    std::swap(scores[from], scores[best]);
}

void Worker::update_quiet_stats(const Move& best, std::span<const Move> tried, int depth, int ply) {
    auto& killers = killers_[static_cast<std::size_t>(ply)];
    if (!same_move(killers[0], best)) {
        killers[1] = killers[0];
        killers[0] = best;
    }
    auto& table = history_[static_cast<std::size_t>(pos_.side_to_move())];
    const int bonus = std::min(depth * depth, 1200);
    // h += bonus - h·|bonus|/Max: the closer h is to ±Max, the less it moves.
    auto update = [&](const Move& m, int b) {
        int& h = table[static_cast<std::size_t>(m.from)][static_cast<std::size_t>(m.to)];
        h += b - h * std::abs(b) / MaxHistory;
    };
    update(best, bonus);
    for (const Move& m : tried) update(m, -bonus);
}

int Worker::qsearch(int alpha, int beta, int ply) {
    pv_len_[static_cast<std::size_t>(ply)] = ply;
    count_node();
    if (stopped()) return 0;
    const bool in_check = pos_.in_check();
    if (ply >= MaxPly - 1) return in_check ? 0 : eval_->evaluate(pos_);

    int best = -Infinity;
    if (!in_check) {
        // "Stand pat": we don't have to capture, so the static eval is a lower bound.
        best = eval_->evaluate(pos_);
        if (best >= beta) return best;
        alpha = std::max(alpha, best);
    }
    MoveList moves;
    if (in_check) pos_.generate<GenType::All>(moves);  // every evasion, or we'd miss mates
    else pos_.generate<GenType::Captures>(moves);
    if (in_check && moves.empty()) return mated_in(ply);

    // score_moves fills the first moves.size(); zeroing the rest every node costs time.
    std::array<int, MoveList::Capacity> scores;  // NOLINT(cppcoreguidelines-pro-type-member-init)
    score_moves(moves, scores, Move{}, ply);
    for (std::size_t i = 0; i < moves.size(); ++i) {
        pick_best(moves, scores, i);
        const Move m = moves[i];
        const UndoInfo undo = make_move(m);
        const int score = -qsearch(-beta, -alpha, ply + 1);
        unmake_move(m, undo);
        if (stopped()) return 0;
        if (score > best) {
            best = score;
            if (score > alpha) {
                alpha = score;
                update_pv(ply, m);
                if (alpha >= beta) break;
            }
        }
    }
    return best;
}

int Worker::negamax(int alpha, int beta, int depth, int ply, bool null_allowed) {
    pv_len_[static_cast<std::size_t>(ply)] = ply;
    const bool root = ply == 0;
    const bool pv_node = beta - alpha > 1;
    const bool in_check = pos_.in_check();
    if (in_check) ++depth;  // check extension: never stop searching while in check

    if (depth <= 0) return features().quiescence ? qsearch(alpha, beta, ply) : eval_->evaluate(pos_);

    count_node();
    if (stopped()) return 0;
    if (!root) {
        // Draws: 50-move rule, repetition (any repeat within the search counts), bare kings.
        if (pos_.halfmove_clock() >= 100 || is_repetition() || pos_.insufficient_material()) return 0;
        if (ply >= MaxPly - 1) return in_check ? 0 : eval_->evaluate(pos_);
        // Mate distance pruning: no line from here can beat mating at the next ply.
        alpha = std::max(alpha, mated_in(ply));
        beta = std::min(beta, mate_in(ply + 1));
        if (alpha >= beta) return alpha;
    }

    const std::uint64_t key = pos_.hash();
    Move tt_move{};
    if (features().transposition_table) {
        if (const auto entry = owner_.tt_.probe(key)) {
            tt_move = entry->move;
            const int score = score_from_tt(entry->score, ply);
            if (!pv_node && entry->depth >= depth &&
                (entry->bound == Bound::Exact || (entry->bound == Bound::Lower && score >= beta) ||
                 (entry->bound == Bound::Upper && score <= alpha)))
                return score;
        }
    }

    // Null-move pruning: if we could skip our move and *still* be at or above
    // beta after a reduced search, a real move will almost surely be too.
    // Unsafe in check (passing is illegal) and in pawn endgames (zugzwang).
    if (features().null_move && !pv_node && !in_check && null_allowed && depth >= 3) {
        if (eval_->evaluate(pos_) >= beta && has_non_pawn_material(pos_, pos_.side_to_move())) {
            const int r = 2 + depth / 6;
            const UndoInfo undo = make_null_move();
            const int score = -negamax(-beta, -beta + 1, depth - 1 - r, ply + 1, false);
            unmake_null_move(undo);
            if (stopped()) return 0;
            if (score >= beta) return is_mate(score) ? beta : score;  // don't trust a mate found by passing
        }
    }

    MoveList moves;
    pos_.generate(moves);
    if (moves.empty()) return in_check ? mated_in(ply) : 0;  // checkmate or stalemate
    if (root && !limits_.searchmoves.empty()) filter(moves, limits_.searchmoves, true);   // go searchmoves
    if (root && !excluded_.empty()) filter(moves, excluded_, false);                          // MultiPV
    // score_moves fills the first moves.size(); zeroing the rest every node costs time.
    std::array<int, MoveList::Capacity> scores;  // NOLINT(cppcoreguidelines-pro-type-member-init)
    score_moves(moves, scores, tt_move, ply);

    const int old_alpha = alpha;
    int best = -Infinity;
    Move best_move{};
    std::array<Move, 64> quiets_tried;
    std::size_t quiet_count = 0;
    const auto& killers = killers_[static_cast<std::size_t>(ply)];

    for (std::size_t i = 0; i < moves.size(); ++i) {
        pick_best(moves, scores, i);
        const Move m = moves[i];
        const bool quiet = !pos_.is_capture(m) && m.flag != MoveFlag::Promotion;
        const bool killer = same_move(m, killers[0]) || same_move(m, killers[1]);

        const UndoInfo undo = make_move(m);
        const bool gives_check = pos_.in_check();
        const int new_depth = depth - 1;
        int score = 0;

        if (i == 0) {
            score = -negamax(-beta, -alpha, new_depth, ply + 1, true);
        } else {
            int r = 0;
            if (features().late_move_reductions && depth >= 3 && i >= 3 && quiet && !killer && !in_check && !gives_check) {
                r = reductions().r[static_cast<std::size_t>(std::min(depth, 63))][std::min<std::size_t>(i, 63)];
                if (pv_node) --r;
                r = std::clamp(r, 0, new_depth - 1);
            }
            if (features().pvs) {
                // Prove the move is no better than alpha with a null window, cheaply.
                score = -negamax(-alpha - 1, -alpha, new_depth - r, ply + 1, true);
                if (score > alpha && r > 0) score = -negamax(-alpha - 1, -alpha, new_depth, ply + 1, true);
                if (score > alpha && score < beta) score = -negamax(-beta, -alpha, new_depth, ply + 1, true);
            } else {
                score = -negamax(-beta, -alpha, new_depth - r, ply + 1, true);
                if (score > alpha && r > 0) score = -negamax(-beta, -alpha, new_depth, ply + 1, true);
            }
        }

        unmake_move(m, undo);
        if (stopped()) return 0;

        if (score > best) {
            best = score;
            best_move = m;
            if (score > alpha) {
                alpha = score;
                update_pv(ply, m);
                if (alpha >= beta) {
                    if (quiet) update_quiet_stats(m, std::span<const Move>(quiets_tried.data(), quiet_count), depth, ply);
                    break;
                }
            }
        }
        if (quiet && quiet_count < quiets_tried.size()) quiets_tried[quiet_count++] = m;
    }

    // MultiPV: a root searched without some of its moves has a score and best
    // move that aren't the position's own. Storing them would mislead the next
    // iteration's line 1, so the root is stored only when nothing was excluded.
    if (root && !excluded_.empty()) return best;
    const Bound bound = best >= beta ? Bound::Lower : alpha > old_alpha ? Bound::Exact : Bound::Upper;
    // A fail-low has no reliable best move: store none (the TT keeps the old one).
    owner_.tt_.store(key, bound == Bound::Upper ? Move{} : best_move, score_to_tt(best, ply), depth, bound);
    return best;
}

// One iteration at `depth`: limits_.multipv root searches, each without the
// root moves the earlier ones chose. Returns the lines best first (empty if
// the search was stopped before all of them finished).
std::vector<Line> Worker::search_lines(int depth) {
    std::vector<Line> lines;
    excluded_.clear();
    for (int k = 0; k < limits_.multipv; ++k) {
        const int score = negamax(-Infinity, Infinity, depth, 0, false);
        if (stopped()) return {};
        lines.push_back(Line{score, {pv_[0].begin(), pv_[0].begin() + pv_len_[0]}});
        if (lines.back().pv.empty()) break;  // no root move
        excluded_.push_back(lines.back().pv.front());
    }
    excluded_.clear();
    // Later lines are searched with a narrower root, so now and then one
    // scores above an earlier one: sort, keeping the search's order on ties.
    std::ranges::stable_sort(lines, std::greater{}, &Line::score);
    return lines;
}

void Worker::run() {
    const int max_depth = limits_.depth > 0 ? std::min(limits_.depth, MaxPly - 1) : MaxPly - 1;
    const bool main = id_ == 0;
    // Lazy SMP: odd helpers start one ply deeper, so the threads don't all
    // search the same depth at the same time.
    for (int depth = main ? 1 : 1 + (id_ % 2); depth <= max_depth; ++depth) {
        std::vector<Line> lines = search_lines(depth);
        if (stopped()) break;  // unfinished: keep the last full iteration
        completed_depth_ = depth;
        lines_ = std::move(lines);
        if (!main) continue;
        if (elapsed() >= budget_) break;
        const int score = lines_.front().score;
        if (is_mate(score) && MateScore - std::abs(score) <= depth) break;  // the shortest mate is proven
    }
}

// ---------------------------------------------------------------------------
// Search
// ---------------------------------------------------------------------------

int depth_for_strength(int skill_level, int elo) {
    if (elo > 0) return std::clamp((elo - 1000) / 150 + 1, 1, 12);
    if (skill_level < 20) return 1 + std::max(0, skill_level) / 2;
    return 0;
}

Search::Search(Options options, std::unique_ptr<Evaluator> evaluator)
    : options_(options),
      evaluator_(evaluator ? std::move(evaluator) : std::make_unique<PestoEvaluator>()),
      tt_(options.hash_mb) {
    options_.threads = std::clamp(options_.threads, 1, 256);
    for (int i = 0; i < options_.threads; ++i) workers_.push_back(std::make_unique<Worker>(*this, i));
}

Search::~Search() = default;

void Search::new_game() {
    tt_.clear();
    for (auto& w : workers_) w->clear();
}

Result Search::go(const Position& root, std::span<const std::uint64_t> history, const Limits& limits,
                  std::stop_token cancel) {
    const auto start = Clock::now();
    stop_.store(false, std::memory_order_relaxed);
    tt_.new_search();

    Result result;
    MoveList legal;
    root.generate(legal);
    if (!limits.searchmoves.empty()) filter(legal, limits.searchmoves, true);
    if (legal.empty()) {  // nothing to search: mated or stalemated
        result.score = root.in_check() ? mated_in(0) : 0;
        return result;
    }

    // Never ask for more lines than there are moves to fill them.
    Limits capped = limits;
    capped.multipv = std::clamp(limits.multipv, 1, static_cast<int>(legal.size()));
    // A fixed time per move, less 10 ms for the work outside the search (at least 1 ms).
    const Millis budget = limits.movetime.count() > 0 ? std::max(Millis(1), limits.movetime - Millis(10)) : Millis::max();
    for (auto& w : workers_) w->setup(root, history, capped, start, budget, cancel);

    {
        std::vector<std::jthread> helpers;  // joined at the end of this block
        for (std::size_t i = 1; i < workers_.size(); ++i)
            helpers.emplace_back([w = workers_[i].get()] { w->run(); });
        workers_[0]->run();
        stop_.store(true, std::memory_order_relaxed);  // main is done: helpers too
    }
    const Worker* best = workers_[0].get();
    for (const auto& w : workers_)
        if (w->completed_depth() > best->completed_depth() && !w->lines().empty()) best = w.get();

    result.depth = best->completed_depth();
    result.lines = best->lines();
    // Can't happen, but never return no move.
    if (result.lines.empty()) result.lines.emplace_back();
    if (result.lines.front().pv.empty()) result.lines.front().pv.push_back(legal[0]);
    result.score = result.lines.front().score;
    result.pv = result.lines.front().pv;
    result.best = result.pv[0];
    for (const auto& w : workers_) result.nodes += w->nodes();
    return result;
}

}  // namespace chess::search

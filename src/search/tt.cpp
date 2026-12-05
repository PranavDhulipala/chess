#include "search/tt.hpp"

#include <algorithm>
#include <bit>
#include <utility>

namespace chess::search {

namespace {

// The 64-bit data word:
//   bits  0..15  move: from (6) | to (6) | promotion piece type (3); 0 = no move
//   bits 16..31  score (int16)
//   bits 32..39  depth (0..255)
//   bits 40..41  bound
//   bits 42..47  age of the search that wrote it
// The move flag (castling, en passant ...) is not stored: the search only uses
// a TT move after finding the same from/to/promotion in its legal move list.
constexpr std::uint64_t encode_move(Move m) {
    if (m.from == NoSquare) return 0;
    return static_cast<std::uint64_t>(m.from) | (static_cast<std::uint64_t>(m.to) << 6) |
           (static_cast<std::uint64_t>(std::to_underlying(m.promotion)) << 12);
}
constexpr Move decode_move(std::uint64_t bits) {
    if ((bits & 0xFFFF) == 0) return Move{};
    Move m{static_cast<Square>(bits & 63), static_cast<Square>((bits >> 6) & 63)};
    m.promotion = static_cast<PieceType>((bits >> 12) & 7);
    if (m.promotion != PieceType::None) m.flag = MoveFlag::Promotion;
    return m;
}

constexpr std::uint64_t pack(Move move, int score, int depth, Bound bound, std::uint8_t age) {
    return encode_move(move) | (static_cast<std::uint64_t>(static_cast<std::uint16_t>(static_cast<std::int16_t>(score))) << 16) |
           (static_cast<std::uint64_t>(std::clamp(depth, 0, 255)) << 32) |
           (static_cast<std::uint64_t>(std::to_underlying(bound)) << 40) | (static_cast<std::uint64_t>(age) << 42);
}
constexpr int depth_of(std::uint64_t data) { return static_cast<int>((data >> 32) & 0xFF); }
constexpr Bound bound_of(std::uint64_t data) { return static_cast<Bound>((data >> 40) & 3); }
constexpr std::uint8_t age_of(std::uint64_t data) { return static_cast<std::uint8_t>((data >> 42) & 0x3F); }
constexpr int score_of(std::uint64_t data) { return static_cast<std::int16_t>(static_cast<std::uint16_t>((data >> 16) & 0xFFFF)); }

static_assert(score_of(pack(Move{}, -MateScore + 3, 7, Bound::Lower, 5)) == -MateScore + 3);
static_assert(depth_of(pack(Move{}, 0, 7, Bound::Lower, 5)) == 7);
static_assert(decode_move(encode_move(Move{12, 28})) == Move{12, 28});

}  // namespace

TranspositionTable::TranspositionTable(std::size_t megabytes) { resize(megabytes); }

void TranspositionTable::resize(std::size_t megabytes) {
    const std::size_t bytes = std::max<std::size_t>(megabytes, 1) * 1024 * 1024;
    bucket_count_ = std::bit_floor(bytes / sizeof(Bucket));
    buckets_ = std::make_unique<Bucket[]>(bucket_count_);  // value-initialised: all zero
}

void TranspositionTable::clear() {
    for (std::size_t i = 0; i < bucket_count_; ++i) {
        for (Slot& slot : buckets_[i].entries) {
            slot.check.store(0, std::memory_order_relaxed);
            slot.data.store(0, std::memory_order_relaxed);
        }
    }
    age_ = 0;
}

std::optional<TTEntry> TranspositionTable::probe(std::uint64_t key) const {
    // BEGIN SOLUTION(track9): Read each slot of the key's bucket (relaxed loads); accept one only if check ^ data == key; decode it.
    for (const Slot& slot : bucket(key).entries) {
        const std::uint64_t data = slot.data.load(std::memory_order_relaxed);
        const std::uint64_t check = slot.check.load(std::memory_order_relaxed);
        if (data != 0 && (check ^ data) == key)
            return TTEntry{decode_move(data), score_of(data), depth_of(data), bound_of(data)};
    }
    return std::nullopt;
    // STUB (void)key;
    // STUB return std::nullopt;
    // END SOLUTION
}

void TranspositionTable::store(std::uint64_t key, Move move, int score, int depth, Bound bound) {
    // BEGIN SOLUTION(track9): Pick a slot (same key, else the least valuable: shallow or old), keep the old move if we have none, write data then check.
    Bucket& b = bucket(key);
    Slot* target = nullptr;
    std::uint64_t old = 0;
    int worst = 1 << 30;
    for (Slot& slot : b.entries) {
        const std::uint64_t data = slot.data.load(std::memory_order_relaxed);
        if (data == 0 || (slot.check.load(std::memory_order_relaxed) ^ data) == key) {
            target = &slot;  // empty, or this very position: always ours
            old = data;
            break;
        }
        // Value of keeping an entry: its depth, minus a penalty per search it is old.
        const int age_gap = (age_ - age_of(data)) & AgeMask;
        const int value = depth_of(data) - 8 * age_gap;
        if (value < worst) {
            worst = value;
            target = &slot;
        }
    }
    if (old != 0) {
        // Same position: don't let a shallow, inexact result replace a deeper one
        // from this search; and keep the old best move if the new search has none.
        if (bound != Bound::Exact && depth + 2 < depth_of(old) && age_of(old) == age_) return;
        if (move.from == NoSquare) move = decode_move(old);
    }
    const std::uint64_t data = pack(move, score, depth, bound, age_);
    target->data.store(data, std::memory_order_relaxed);
    target->check.store(key ^ data, std::memory_order_relaxed);
    // STUB (void)key; (void)move; (void)score; (void)depth; (void)bound;
    // END SOLUTION
}

int TranspositionTable::hashfull() const {
    int used = 0;
    const std::size_t sample = std::min<std::size_t>(250, bucket_count_);
    for (std::size_t i = 0; i < sample; ++i) {
        for (const Slot& slot : buckets_[i].entries) {
            const std::uint64_t data = slot.data.load(std::memory_order_relaxed);
            if (data != 0 && age_of(data) == age_) ++used;
        }
    }
    return static_cast<int>(used * 1000 / (sample * SlotsPerBucket));
}

}  // namespace chess::search

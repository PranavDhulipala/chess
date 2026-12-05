#pragma once
// The transposition table (track 9): a big hash table from Zobrist key to
// "what we already know about this position": the best move found, a score,
// how deep that score was searched, and whether it is exact or only a bound.
//
// Layout. The table is an array of 64-byte buckets (one cache line), each
// holding 4 slots of two 64-bit words. A key picks one bucket; a probe reads
// at most one cache line.
//
// Lock-free sharing (Lazy SMP). All search threads read and write the table
// with no lock. Each slot stores
//
//     check = key ^ data        data = move | score | depth | bound | age
//
// as two separate relaxed atomic 64-bit words. A reader accepts a slot only
// if check ^ data == key. If two writers interleave (thread A writes data,
// thread B writes data and check, A writes check), the slot holds A's check
// with B's data, which no longer XORs to either key: the probe simply
// misses. A "torn" entry is never *used*; at worst one entry is lost, which
// costs a little search effort and never correctness. That is the whole race
// tolerance: no lock, no CAS, just a checksum. (Relaxed atomics, rather than
// plain uint64_t, make the concurrent access defined behaviour in C++; on
// x86-64 and ARM64 they compile to ordinary loads and stores.)
//
// Collisions. Two different positions can share a bucket (that's what the
// slots are for) and, with odds of about 1 in 2^64 per probe, even a full
// 64-bit key. The search therefore never trusts the stored move blindly: it
// only uses it if it is in the current position's legal move list.
//
// Replacement. In a full bucket we overwrite the slot that is worth least:
// shallow entries, and entries from earlier searches (an "age" counter
// increments each `go`), go first. The same position always overwrites its
// own slot, keeping the old move if the new search has none.
//
// Mate scores. "Mate in 3 plies" is relative to the *root*, but an entry is
// read again from other paths at other plies. So scores are stored relative
// to the node ("mate in 3 plies from here") and converted back on probe.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

#include "core/movelist.hpp"
#include "core/types.hpp"
#include "search/score.hpp"

namespace chess::search {

enum class Bound : std::uint8_t {
    None = 0,
    Upper = 1,  // fail low: the real score is <= score (no move reached alpha)
    Lower = 2,  // fail high: the real score is >= score (a move reached beta)
    Exact = 3,  // a PV node: score is exact
};

struct TTEntry {
    Move move;     // Move{} if none
    int score = 0;  // node-relative (see score_from_tt)
    int depth = 0;
    Bound bound = Bound::None;
};

// Mate-score adjustment: root-relative <-> node-relative.
// BEGIN SOLUTION(track9): Mate scores: convert "mate in N from the root" to "mate in N from this node" for storing, and back on probing.
constexpr int score_to_tt(int score, int ply) {
    if (score >= MateBound) return score + ply;
    if (score <= -MateBound) return score - ply;
    return score;
}
constexpr int score_from_tt(int score, int ply) {
    if (score >= MateBound) return score - ply;
    if (score <= -MateBound) return score + ply;
    return score;
}
// STUB constexpr int score_to_tt(int score, int) { return score; }
// STUB constexpr int score_from_tt(int score, int) { return score; }
// END SOLUTION

class TranspositionTable {
public:
    explicit TranspositionTable(std::size_t megabytes = 16);

    // Reallocates (and clears). Rounds down to a power of two buckets.
    void resize(std::size_t megabytes);
    void clear();
    // Call at the start of every search: entries from older searches become
    // the first to be replaced.
    void new_search() { age_ = static_cast<std::uint8_t>((age_ + 1) & AgeMask); }

    std::optional<TTEntry> probe(std::uint64_t key) const;
    void store(std::uint64_t key, Move move, int score, int depth, Bound bound);

    // Permille of slots in use by the current search (UCI "hashfull").
    int hashfull() const;
    std::size_t bucket_count() const { return bucket_count_; }
    static constexpr std::size_t SlotsPerBucket = 4;

private:
    struct Slot {
        std::atomic<std::uint64_t> check{0};  // key ^ data
        std::atomic<std::uint64_t> data{0};
    };
    struct alignas(64) Bucket {
        Slot entries[SlotsPerBucket];
    };
    static_assert(sizeof(Bucket) == 64, "one bucket = one cache line");
    static constexpr std::uint8_t AgeMask = 0x3F;  // 6 bits

    Bucket& bucket(std::uint64_t key) const { return buckets_[key & (bucket_count_ - 1)]; }

    std::unique_ptr<Bucket[]> buckets_;
    std::size_t bucket_count_ = 0;
    std::uint8_t age_ = 0;
};

}  // namespace chess::search

/**
 * @file tt.hpp
 * @brief The transposition table: a big hash table from Zobrist key to what
 *        the search already knows about a position: the best move found, a
 *        score, how deep that score was searched, and whether it is exact or
 *        only a bound.
 *
 * Layout. The table is an array of 64-byte buckets (one cache line), each
 * holding 4 slots of two 64-bit words. A key picks one bucket; a probe reads
 * at most one cache line.
 *
 * Lock-free sharing (Lazy SMP). All search threads read and write the table
 * with no lock. Each slot stores
 *
 *     check = key ^ data        data = move | score | depth | bound | age
 *
 * as two separate relaxed atomic 64-bit words. A reader accepts a slot only
 * if check ^ data == key. If two writers interleave (thread A writes data,
 * thread B writes data and check, A writes check), the slot holds A's check
 * with B's data, which no longer XORs to either key: the probe simply misses.
 * A torn entry is never used; at worst one entry is lost, which costs a
 * little search effort and never correctness. That is the whole race
 * tolerance: no lock, no CAS, just a checksum. Relaxed atomics, rather than
 * plain uint64_t, make the concurrent access defined behaviour in C++; on
 * x86-64 and ARM64 they compile to ordinary loads and stores.
 *
 * Collisions. Two different positions can share a bucket (that's what the
 * slots are for) and, with odds of about 1 in 2^64 per probe, even a full
 * 64-bit key. The search therefore never trusts the stored move blindly: it
 * only uses it if it is in the current position's legal move list.
 *
 * Replacement. In a full bucket the slot worth least is overwritten: shallow
 * entries, and entries from earlier searches (an age counter increments each
 * go()), go first. The same position always overwrites its own slot, keeping
 * the old move if the new search has none.
 *
 * Mate scores. "Mate in 3 plies" is relative to the root, but an entry is
 * read again from other paths at other plies. So scores are stored relative
 * to the node ("mate in 3 plies from here") and converted back on probe.
 */
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

#include "core/movelist.hpp"
#include "core/types.hpp"
#include "search/score.hpp"

namespace chess::search {

/** @brief What a stored score says about the real score. */
enum class Bound : std::uint8_t {
    None = 0,
    Upper = 1,  // fail low: the real score is <= score (no move reached alpha)
    Lower = 2,  // fail high: the real score is >= score (a move reached beta)
    Exact = 3,  // a PV node: score is exact
};

/** @brief What a probe found for a position. */
struct TTEntry {
    Move move;     // Move{} if none; carries no MoveFlag except Promotion
    int score = 0;  // node-relative (see score_from_tt)
    int depth = 0;
    Bound bound = Bound::None;
};

/**
 * @brief Converts a score from root-relative to node-relative, for storing.
 * @param score A search score (mate distances counted from the root).
 * @param ply The node's distance from the root.
 * @return The score with mate distances counted from the node; other scores unchanged.
 */
constexpr int score_to_tt(int score, int ply) {
    if (score >= MateBound) return score + ply;
    if (score <= -MateBound) return score - ply;
    return score;
}

/**
 * @brief Converts a stored score back from node-relative to root-relative.
 * @param score The score as stored.
 * @param ply The probing node's distance from the root.
 * @return The score with mate distances counted from the root; other scores unchanged.
 */
constexpr int score_from_tt(int score, int ply) {
    if (score >= MateBound) return score - ply;
    if (score <= -MateBound) return score + ply;
    return score;
}

/**
 * @brief A fixed-size, lock-free hash table shared by all search threads.
 *
 * probe() and store() may be called from any number of threads at once.
 * clear() and new_search() must not run concurrently with them.
 */
class TranspositionTable {
public:
    /**
     * @brief Allocates a zeroed table.
     * @param megabytes The size in MiB, at least 1; rounded down to a power of
     *        two number of buckets.
     */
    explicit TranspositionTable(std::size_t megabytes = 16);

    /** @brief Empties every slot and resets the age. */
    void clear();

    /**
     * @brief Starts a new search: entries from older searches become the
     *        first to be replaced.
     */
    void new_search() { age_ = static_cast<std::uint8_t>((age_ + 1) & AgeMask); }

    /**
     * @brief Looks a position up.
     * @param key The position's Zobrist key.
     * @return The stored entry, with its score still node-relative; nullopt if
     *         the position is not stored or its slot was torn.
     */
    std::optional<TTEntry> probe(std::uint64_t key) const;

    /**
     * @brief Stores what a search found for a position.
     * @param key The position's Zobrist key.
     * @param move The best move, or Move{} to keep the stored one.
     * @param score The score, node-relative (see score_to_tt); must fit in 16 bits.
     * @param depth The depth searched, clamped to 0..255.
     * @param bound Whether `score` is exact or a bound.
     * @note A non-exact result more than 2 plies shallower than the stored
     *       entry for the same position, from the same search, is dropped.
     */
    void store(std::uint64_t key, Move move, int score, int depth, Bound bound);

    /** @brief The number of buckets, a power of two. */
    std::size_t bucket_count() const { return bucket_count_; }

    /** @brief Slots in each 64-byte bucket. */
    static constexpr std::size_t SlotsPerBucket = 4;

private:
    /** @brief One entry: two words, valid only while check ^ data is the key. */
    struct Slot {
        std::atomic<std::uint64_t> check{0};  // key ^ data
        std::atomic<std::uint64_t> data{0};
    };
    /** @brief The slots one key can use; exactly one cache line. */
    struct alignas(64) Bucket {
        Slot entries[SlotsPerBucket];
    };
    static_assert(sizeof(Bucket) == 64, "one bucket = one cache line");
    static constexpr std::uint8_t AgeMask = 0x3F;  // the age field is 6 bits wide

    /**
     * @brief The bucket a key maps to.
     * @param key A Zobrist key; its low bits pick the bucket.
     * @return The bucket.
     */
    Bucket& bucket(std::uint64_t key) const { return buckets_[key & (bucket_count_ - 1)]; }

    std::unique_ptr<Bucket[]> buckets_;
    std::size_t bucket_count_ = 0;
    std::uint8_t age_ = 0;  // the current search's age, stamped into every store
};

}  // namespace chess::search

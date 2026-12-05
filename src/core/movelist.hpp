#pragma once
// Allocation-free move storage (track 2).
//
// MoveList: a fixed-capacity list on the stack. No chess position has more
// than 218 legal moves, but crazyhouse (track 13) can pass 300: every piece in
// hand may be dropped on every empty square. So 512 slots, and the move
// generator never touches the heap. The slots are left uninitialised (a union
// member is not constructed until we construct it), so creating a MoveList
// costs nothing, unlike std::array<Move, 512> which would initialise 512 moves
// every node; the unused tail is never touched, so it costs stack space only.
//
// PackedMove: the same information as Move in 16 bits, for when moves are
// stored by the million (transposition tables, opening books, game databases).

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>

#include "core/types.hpp"

namespace chess {

class MoveList {
public:
    static constexpr std::size_t Capacity = 512;
    using value_type = Move;
    using iterator = Move*;
    using const_iterator = const Move*;

    MoveList() noexcept {}  // deliberately leaves moves_ unconstructed
    MoveList(const MoveList& other) noexcept { *this = other; }
    MoveList& operator=(const MoveList& other) noexcept {
        size_ = other.size_;
        std::copy_n(other.moves_, size_, moves_);  // copy only the live moves, not all of them
        return *this;
    }
    ~MoveList() = default;  // Move is trivially destructible: nothing to do

    // BEGIN SOLUTION(track2): Append without allocating: construct the move in the next free slot.
    void push_back(const Move& m) noexcept {
        assert(size_ < Capacity && "MoveList overflow");
        std::construct_at(moves_ + size_, m);  // placement new, spelled the C++20 way
        ++size_;
    }
    // STUB void push_back(const Move&) noexcept {}
    // END SOLUTION

    void clear() noexcept { size_ = 0; }
    void resize_down(std::size_t n) noexcept {
        assert(n <= size_);
        size_ = n;
    }
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

    Move* begin() noexcept { return moves_; }
    Move* end() noexcept { return moves_ + size_; }
    const Move* begin() const noexcept { return moves_; }
    const Move* end() const noexcept { return moves_ + size_; }
    Move* data() noexcept { return moves_; }
    const Move* data() const noexcept { return moves_; }
    Move& operator[](std::size_t i) noexcept { return moves_[i]; }
    const Move& operator[](std::size_t i) const noexcept { return moves_[i]; }

    [[nodiscard]] bool contains(const Move& m) const { return std::find(begin(), end(), m) != end(); }
    operator std::span<const Move>() const noexcept { return {moves_, size_}; }

private:
    std::size_t size_ = 0;
    union {
        Move moves_[Capacity];
    };
};

// 16 bits: from (6) | to (6) | kind (4).
class PackedMove {
public:
    constexpr PackedMove() = default;

    // kind: 0 normal, 1 double push, 2 en passant, 3 O-O, 4 O-O-O, 8..11 promotion to N, B, R, Q;
    // track 13 drops: 5 pawn, 12..15 N, B, R, Q (from == to).
    // BEGIN SOLUTION(track2): Pack a Move into 16 bits and unpack it again.
    static constexpr PackedMove pack(const Move& m) {
        std::uint16_t kind = 0;
        switch (m.flag) {
            case MoveFlag::Normal: kind = 0; break;
            case MoveFlag::DoublePush: kind = 1; break;
            case MoveFlag::EnPassant: kind = 2; break;
            case MoveFlag::CastleKing: kind = 3; break;
            case MoveFlag::CastleQueen: kind = 4; break;
            case MoveFlag::Promotion:
                kind = static_cast<std::uint16_t>(8 + std::to_underlying(m.promotion) - std::to_underlying(PieceType::Knight));
                break;
            case MoveFlag::Drop:  // track 13: 5 = pawn drop, 12..15 = knight..queen drop
                kind = static_cast<std::uint16_t>(m.promotion == PieceType::Pawn
                                                      ? 5
                                                      : 12 + std::to_underlying(m.promotion) - std::to_underlying(PieceType::Knight));
                break;
        }
        return PackedMove{static_cast<std::uint16_t>(m.from | (m.to << 6) | (kind << 12))};
    }
    constexpr Move unpack() const {
        Move m{bits_ & 63, (bits_ >> 6) & 63};
        const int kind = bits_ >> 12;
        if (kind == 5 || kind >= 12) {
            m.flag = MoveFlag::Drop;
            m.promotion = kind == 5 ? PieceType::Pawn : static_cast<PieceType>(std::to_underlying(PieceType::Knight) + kind - 12);
        } else if (kind >= 8) {
            m.flag = MoveFlag::Promotion;
            m.promotion = static_cast<PieceType>(std::to_underlying(PieceType::Knight) + kind - 8);
        } else {
            constexpr MoveFlag flags[] = {MoveFlag::Normal, MoveFlag::DoublePush, MoveFlag::EnPassant,
                                          MoveFlag::CastleKing, MoveFlag::CastleQueen};
            m.flag = flags[kind];
        }
        return m;
    }
    // STUB static constexpr PackedMove pack(const Move&) { return {}; }
    // STUB constexpr Move unpack() const { return {}; }
    // END SOLUTION

    [[nodiscard]] constexpr std::uint16_t bits() const { return bits_; }
    constexpr bool operator==(const PackedMove&) const = default;

private:
    constexpr explicit PackedMove(std::uint16_t bits) : bits_(bits) {}
    std::uint16_t bits_ = 0;
};
static_assert(sizeof(PackedMove) == 2);

}  // namespace chess

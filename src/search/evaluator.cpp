#include "search/evaluator.hpp"

#include "search/variant_eval.hpp"

#include <array>
#include <cstddef>
#include <utility>

namespace chess::search {

namespace {

// The PeSTO tables, as published on the Chess Programming Wiki. Each table is
// written the way a diagram is drawn: from White's side, a8 first, h1 last.
// So for a white piece on square s (a1 = 0) the entry is table[s ^ 56]
// (flip the rank); for a black piece it is table[s] (mirror for free).
using Table = std::array<int, 64>;

// Indexed by PieceType - 1: pawn, knight, bishop, rook, queen, king.
constexpr std::array<int, 6> MgValue{82, 337, 365, 477, 1025, 0};
constexpr std::array<int, 6> EgValue{94, 281, 297, 512, 936, 0};
constexpr std::array<int, 6> PhaseWeight{0, 1, 1, 2, 4, 0};
constexpr int MaxPhase = 24;

constexpr Table MgPawn{
    0,   0,   0,   0,   0,   0,   0,  0,    //
    98,  134, 61,  95,  68,  126, 34, -11,  //
    -6,  7,   26,  31,  65,  56,  25, -20,  //
    -14, 13,  6,   21,  23,  12,  17, -23,  //
    -27, -2,  -5,  12,  17,  6,   10, -25,  //
    -26, -4,  -4,  -10, 3,   3,   33, -12,  //
    -35, -1,  -20, -23, -15, 24,  38, -22,  //
    0,   0,   0,   0,   0,   0,   0,  0,
};
constexpr Table EgPawn{
    0,   0,   0,   0,   0,   0,   0,   0,    //
    178, 173, 158, 134, 147, 132, 165, 187,  //
    94,  100, 85,  67,  56,  53,  82,  84,   //
    32,  24,  13,  5,   -2,  4,   17,  17,   //
    13,  9,   -3,  -7,  -7,  -8,  3,   -1,   //
    4,   7,   -6,  1,   0,   -5,  -1,  -8,   //
    13,  8,   8,   10,  13,  0,   2,   -7,   //
    0,   0,   0,   0,   0,   0,   0,   0,
};
constexpr Table MgKnight{
    -167, -89, -34, -49, 61,  -97, -15, -107,  //
    -73,  -41, 72,  36,  23,  62,  7,   -17,   //
    -47,  60,  37,  65,  84,  129, 73,  44,    //
    -9,   17,  19,  53,  37,  69,  18,  22,    //
    -13,  4,   16,  13,  28,  19,  21,  -8,    //
    -23,  -9,  12,  10,  19,  17,  25,  -16,   //
    -29,  -53, -12, -3,  -1,  18,  -14, -19,   //
    -105, -21, -58, -33, -17, -28, -19, -23,
};
constexpr Table EgKnight{
    -58, -38, -13, -28, -31, -27, -63, -99,  //
    -25, -8,  -25, -2,  -9,  -25, -24, -52,  //
    -24, -20, 10,  9,   -1,  -9,  -19, -41,  //
    -17, 3,   22,  22,  22,  11,  8,   -18,  //
    -18, -6,  16,  25,  16,  17,  4,   -18,  //
    -23, -3,  -1,  15,  10,  -3,  -20, -22,  //
    -42, -20, -10, -5,  -2,  -20, -23, -44,  //
    -29, -51, -23, -15, -22, -18, -50, -64,
};
constexpr Table MgBishop{
    -29, 4,  -82, -37, -25, -42, 7,   -8,   //
    -26, 16, -18, -13, 30,  59,  18,  -47,  //
    -16, 37, 43,  40,  35,  50,  37,  -2,   //
    -4,  5,  19,  50,  37,  37,  7,   -2,   //
    -6,  13, 13,  26,  34,  12,  10,  4,    //
    0,   15, 15,  15,  14,  27,  18,  10,   //
    4,   15, 16,  0,   7,   21,  33,  1,    //
    -33, -3, -14, -21, -13, -12, -39, -21,
};
constexpr Table EgBishop{
    -14, -21, -11, -8, -7, -9,  -17, -24,  //
    -8,  -4,  7,   -12, -3, -13, -4,  -14,  //
    2,   -8,  0,   -1, -2, 6,   0,   4,    //
    -3,  9,   12,  9,  14, 10,  3,   2,    //
    -6,  3,   13,  19, 7,  10,  -3,  -9,   //
    -12, -3,  8,   10, 13, 3,   -7,  -15,  //
    -14, -18, -7,  -1, 4,  -9,  -15, -27,  //
    -23, -9,  -23, -5, -9, -16, -5,  -17,
};
constexpr Table MgRook{
    32,  42,  32,  51,  63, 9,  31,  43,   //
    27,  32,  58,  62,  80, 67, 26,  44,   //
    -5,  19,  26,  36,  17, 45, 61,  16,   //
    -24, -11, 7,   26,  24, 35, -8,  -20,  //
    -36, -26, -12, -1,  9,  -7, 6,   -23,  //
    -45, -25, -16, -17, 3,  0,  -5,  -33,  //
    -44, -16, -20, -9,  -1, 11, -6,  -71,  //
    -19, -13, 1,   17,  16, 7,  -37, -26,
};
constexpr Table EgRook{
    13, 10, 18, 15, 12, 12,  8,   5,    //
    11, 13, 13, 11, -3, 3,   8,   3,    //
    7,  7,  7,  5,  4,  -3,  -5,  -3,   //
    4,  3,  13, 1,  2,  1,   -1,  2,    //
    3,  5,  8,  4,  -5, -6,  -8,  -11,  //
    -4, 0,  -5, -1, -7, -12, -8,  -16,  //
    -6, -6, 0,  2,  -9, -9,  -11, -3,   //
    -9, 2,  3,  -1, -5, -13, 4,   -20,
};
constexpr Table MgQueen{
    -28, 0,   29,  12,  59,  44,  43,  45,   //
    -24, -39, -5,  1,   -16, 57,  28,  54,   //
    -13, -17, 7,   8,   29,  56,  47,  57,   //
    -27, -27, -16, -16, -1,  17,  -2,  1,    //
    -9,  -26, -9,  -10, -2,  -4,  3,   -3,   //
    -14, 2,   -11, -2,  -5,  2,   14,  5,    //
    -35, -8,  11,  2,   8,   15,  -3,  1,    //
    -1,  -18, -9,  10,  -15, -25, -31, -50,
};
constexpr Table EgQueen{
    -9,  22,  22,  27,  27,  19,  10,  20,   //
    -17, 20,  32,  41,  58,  25,  30,  0,    //
    -20, 6,   9,   49,  47,  35,  19,  9,    //
    3,   22,  24,  45,  57,  40,  57,  36,   //
    -18, 28,  19,  47,  31,  34,  39,  23,   //
    -16, -27, 15,  6,   9,   17,  10,  5,    //
    -22, -23, -30, -16, -16, -23, -36, -32,  //
    -33, -28, -22, -43, -5,  -32, -20, -41,
};
constexpr Table MgKing{
    -65, 23,  16,  -15, -56, -34, 2,   13,   //
    29,  -1,  -20, -7,  -8,  -4,  -38, -29,  //
    -9,  24,  2,   -16, -20, 6,   22,  -22,  //
    -17, -20, -12, -27, -30, -25, -14, -36,  //
    -49, -1,  -27, -39, -46, -44, -33, -51,  //
    -14, -14, -22, -46, -44, -30, -15, -27,  //
    1,   7,   -8,  -64, -43, -16, 9,   8,    //
    -15, 36,  12,  -54, 8,   -28, 24,  14,
};
constexpr Table EgKing{
    -74, -35, -18, -18, -11, 15,  4,   -17,  //
    -12, 17,  14,  17,  17,  38,  23,  11,   //
    10,  17,  23,  15,  20,  45,  44,  13,   //
    -8,  22,  24,  27,  26,  33,  26,  3,    //
    -18, -4,  21,  24,  27,  23,  9,   -11,  //
    -19, -3,  11,  21,  23,  16,  7,   -9,   //
    -27, -11, 4,   13,  14,  4,   -5,  -17,  //
    -53, -34, -21, -11, -28, -14, -24, -43,
};

constexpr std::array<const Table*, 6> MgTables{&MgPawn, &MgKnight, &MgBishop, &MgRook, &MgQueen, &MgKing};
constexpr std::array<const Table*, 6> EgTables{&EgPawn, &EgKnight, &EgBishop, &EgRook, &EgQueen, &EgKing};

// Material + table folded into one number per (color, piece, square), at
// compile time, from White's point of view (black entries are negative).
struct Folded {
    std::array<std::array<int, 64>, 12> mg{};
    std::array<std::array<int, 64>, 12> eg{};
};

consteval Folded fold() {
    Folded f;
    for (std::size_t t = 0; t < 6; ++t) {
        for (std::size_t s = 0; s < 64; ++s) {
            f.mg[t][s] = MgValue[t] + (*MgTables[t])[s ^ 56];
            f.eg[t][s] = EgValue[t] + (*EgTables[t])[s ^ 56];
            f.mg[t + 6][s] = -(MgValue[t] + (*MgTables[t])[s]);
            f.eg[t + 6][s] = -(EgValue[t] + (*EgTables[t])[s]);
        }
    }
    return f;
}
constexpr Folded Tables = fold();

// A sanity check the compiler runs: the start position is symmetric, so both
// sides' table sums cancel out.
static_assert(Tables.mg[0][12] == -Tables.mg[6][52], "white e2 pawn mirrors black e7 pawn");

int pesto(const Position& pos) {
    // BEGIN SOLUTION(track9): Sum mg/eg table values and the game phase over all pieces; blend by phase; return from the side to move's view.
    int mg = 0, eg = 0, phase = 0;
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (p.empty()) continue;
        const auto type = static_cast<std::size_t>(std::to_underlying(p.type) - 1);
        const auto index = type + (p.color == Color::Black ? 6 : 0);
        mg += Tables.mg[index][static_cast<std::size_t>(s)];
        eg += Tables.eg[index][static_cast<std::size_t>(s)];
        phase += PhaseWeight[type];
    }
    if (phase > MaxPhase) phase = MaxPhase;  // early promotions can push it past 24
    const int white_view = (mg * phase + eg * (MaxPhase - phase)) / MaxPhase;
    return pos.side_to_move() == Color::White ? white_view : -white_view;
    // STUB (void)pos;
    // STUB return 0;
    // END SOLUTION
}

}  // namespace

int PestoEvaluator::evaluate(const Position& pos) const {
    // Track 13: variants add their own terms (variant_eval.cpp); standard chess pays one branch.
    if (pos.variant() != Variant::Standard) [[unlikely]] return pesto(pos) + variant_bonus(pos);
    return pesto(pos);
}

}  // namespace chess::search

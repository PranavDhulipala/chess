#pragma once
// Search scores (track 9): centipawns from the side to move's point of view,
// with mates encoded as "very large numbers that shrink with distance".
//
//   +MateScore - n   we mate in n plies         (n counted from the root)
//   -MateScore + n   we are mated in n plies
//
// So a quicker mate is a bigger score, and the search prefers it for free.

namespace chess::search {

inline constexpr int MaxPly = 128;            // deepest ply the search ever reaches
inline constexpr int Infinity = 32'001;       // beyond any real score: the initial window
inline constexpr int MateScore = 32'000;
inline constexpr int MateBound = MateScore - MaxPly;  // |score| >= MateBound: a mate score

constexpr int mate_in(int ply) { return MateScore - ply; }
constexpr int mated_in(int ply) { return -MateScore + ply; }
constexpr bool is_mate(int score) { return score >= MateBound || score <= -MateBound; }

// Full moves to mate, as UCI's "score mate N" wants it: positive if we mate,
// negative if we are mated. mate_in(1) (mate with our next move) is "mate 1".
constexpr int mate_moves(int score) { return score > 0 ? (MateScore - score + 1) / 2 : -(MateScore + score) / 2; }

}  // namespace chess::search

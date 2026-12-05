#pragma once
// Time management (track 9): how long to think about one move.
//
// Two limits come out of it:
//   soft  checked between iterations of iterative deepening: past it, don't
//         start another depth (it would probably not finish anyway).
//   hard  checked inside the search every few thousand nodes: past it, abort
//         the current iteration and play the best move of the last full one.

#include <chrono>
#include <cstdint>

#include "core/types.hpp"

namespace chess::search {

using Millis = std::chrono::milliseconds;

// What "go ..." asked for. Zero/false means "not given".
struct Limits {
    int depth = 0;                 // go depth N
    std::uint64_t nodes = 0;       // go nodes N
    Millis movetime{0};            // go movetime N
    Millis wtime{0}, btime{0};     // go wtime / btime: time left on each clock
    Millis winc{0}, binc{0};       // increments per move
    int movestogo = 0;             // moves until the next time control (0: sudden death)
    bool infinite = false;         // go infinite: search until "stop"

    bool timed() const { return movetime.count() > 0 || wtime.count() > 0 || btime.count() > 0; }
};

struct TimeBudget {
    Millis soft = Millis::max();
    Millis hard = Millis::max();
};

// `overhead`: time lost per move outside the search (I/O, the GUI).
TimeBudget plan_time(const Limits& limits, Color us, Millis overhead = Millis(10));

}  // namespace chess::search

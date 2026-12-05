#include "search/time_manager.hpp"

#include <algorithm>

namespace chess::search {

TimeBudget plan_time(const Limits& limits, Color us, Millis overhead) {
    if (limits.infinite) return {};
    if (limits.movetime.count() > 0) {
        // A fixed time per move: use it all (minus the overhead), but at least 1 ms.
        const Millis t = std::max(Millis(1), limits.movetime - overhead);
        return {t, t};
    }
    const Millis left = us == Color::White ? limits.wtime : limits.btime;
    const Millis inc = us == Color::White ? limits.winc : limits.binc;
    if (left.count() <= 0) return {};  // no clock given (go depth / nodes): no time limit

    // BEGIN SOLUTION(track9): Split the clock: a base share (time left / moves to go, plus most of the increment) as soft limit, a few times that (capped at a fraction of the clock) as hard limit.
    // Assume ~30 more moves in sudden death; never plan on more than 50.
    const int moves_to_go = limits.movestogo > 0 ? std::min(limits.movestogo, 50) : 30;
    const Millis usable = std::max(Millis(1), left - overhead);
    const Millis base = usable / moves_to_go + inc * 3 / 4;
    // Never spend more than half the clock on one move, nor leave less than the overhead.
    const Millis hard = std::clamp(base * 4, Millis(1), std::max(Millis(1), usable / 2));
    const Millis soft = std::min(base, hard);
    return {soft, hard};
    // STUB (void)inc;
    // STUB return {Millis(100), Millis(100)};
    // END SOLUTION
}

}  // namespace chess::search

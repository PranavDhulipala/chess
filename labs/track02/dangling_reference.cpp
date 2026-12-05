// Track 2 crash lab: a reference into a std::vector that reallocates.
//
// Game::position() returns `const Position&`, a reference to the last element
// of Game's internal std::vector<Position>. play() pushes a new position; when
// the vector is full it moves everything to a bigger buffer and frees the old
// one. Any reference taken before that now points into freed memory.
//
// Without a sanitizer this usually "works" (the freed memory still holds the
// old bytes), which is what makes the bug dangerous. Build with AddressSanitizer
// and it stops at the bad read with both stacks (allocation and free):
//
//   MSVC:  cmake -B build/asan -DCMAKE_CXX_FLAGS="/fsanitize=address /Zi /EHsc" ...
//   Linux: cmake -B build/asan -DCMAKE_CXX_FLAGS="-fsanitize=address -g -fno-omit-frame-pointer" ...
//
// See docs/labs/track02.md for the write-up and the fix.

#include <iostream>

#include "core/game.hpp"
#include "core/notation.hpp"

int main() {
    chess::Game game;
    const chess::Position& before = game.position();  // a reference into the vector
    for (const char* uci : {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5"})
        game.play_uci(uci);  // reallocates the vector (capacity 1 -> 2 -> 3 -> 4 -> 6 ...)

    // BUG: `before` dangles. ASan: "heap-use-after-free".
    std::cout << "the old position has " << before.legal_moves().size() << " moves\n";

    // The fix, as a user of the API: copy the value if you need it to outlive changes:
    //     const chess::Position before = game.position();
    // or, as the API designer: return by value, or return an index / a stable handle.
    return 0;
}

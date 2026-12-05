#pragma once
// A hint, given in two steps: first only the piece to move, then the move.

#include <optional>
#include <string>

#include "core/types.hpp"

namespace chess {

struct Hint {
    Square from = NoSquare;
    std::optional<Square> to;  // set on the second step
    std::string san;           // set on the second step
    int step = 1;              // 1 or 2
};

}  // namespace chess

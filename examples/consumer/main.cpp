// Uses the installed chess library through find_package(chess).
#include <iostream>

#include "core/notation.hpp"
#include "core/perft.hpp"
#include "core/position.hpp"

int main() {
    const chess::Position start = chess::Position::start();
    std::cout << chess::ascii_board(start) << '\n';
    std::cout << "perft(3) = " << chess::perft(start, 3) << '\n';

    const auto bad = chess::Position::from_fen("not a fen");
    std::cout << "from_fen(\"not a fen\"): " << (bad ? "accepted?!" : bad.error()) << '\n';
    return 0;
}

// chess_book_build OPENINGS.txt BOOK.bin
// Builds the binary opening book chess_analyzerd maps into memory, from a
// text file with one opening per line as UCI moves from the start position.

#include <fstream>
#include <iostream>
#include <sstream>

#include "daemon/opening_book.hpp"

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: chess_book_build OPENINGS.txt BOOK.bin\n";
        return 2;
    }
    std::ifstream in(argv[1]);
    if (!in) {
        std::cerr << "chess_book_build: cannot read " << argv[1] << '\n';
        return 1;
    }
    std::stringstream text;
    text << in.rdbuf();
    auto entries = chess::daemon::book_from_openings(text.str());
    if (!entries) {
        std::cerr << "chess_book_build: " << argv[1] << ": " << entries.error() << '\n';
        return 1;
    }
    const auto n = entries->size();
    if (auto ok = chess::daemon::write_book(argv[2], std::move(*entries)); !ok) {
        std::cerr << "chess_book_build: " << ok.error() << '\n';
        return 1;
    }
    std::cout << "wrote " << argv[2] << " from " << n << " book moves\n";
    return 0;
}

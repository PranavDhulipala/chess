// A broken UCI engine for tests: it does the handshake, then never answers
// "go" (and ignores "stop"). Lets the tests check timeouts, restarts and
// shutdown of a hung engine without Stockfish.

#include <iostream>
#include <string>

int main() {
    std::string line;
    bool hung = false;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (hung) continue;  // deaf from now on (but reads stdin, so writes don't block)
        if (line == "uci") std::cout << "id name HungEngine\nuciok\n" << std::flush;
        else if (line == "isready") std::cout << "readyok\n" << std::flush;
        else if (line.starts_with("go")) hung = true;
        else if (line == "quit") return 0;
    }
    return 0;
}

// chesscpp_engine: our own engine as a UCI program (track 9). Plug it into any
// UCI GUI, or into chess_match / UciEngine.
//
//   chesscpp_engine           read UCI commands from stdin
//   chesscpp_engine bench [N] search the bench positions to depth N, print nodes and nps

#include <iostream>
#include <string>

#include "search/uci_server.hpp"

int main(int argc, char* argv[]) {
    std::ios::sync_with_stdio(false);
    chess::search::UciServer server([](std::string_view line) { std::cout << line << '\n' << std::flush; });

    if (argc > 1 && std::string(argv[1]) == "bench") {
        server.handle(argc > 2 ? std::string("bench ") + argv[2] : std::string("bench"));
        return 0;
    }
    for (std::string line; std::getline(std::cin, line);) {
        if (!server.handle(line)) return 0;
    }
    // stdin closed (a script piped its commands in): let the last search finish.
    server.wait();
    server.handle("quit");
    return 0;
}

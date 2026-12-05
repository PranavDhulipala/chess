// Fuzz target: the PGN reader (tokenizer + parser), and the writer on what
// the reader accepts.
//
// Properties checked:
//   - read_pgn_games never crashes, whatever the bytes;
//   - a game we read can be written, and the written text reads back with
//     the same moves and result.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#include "core/pgn.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size > 64 * 1024) return 0;
    const std::string_view text(reinterpret_cast<const char*>(data), size);

    const auto games = chess::read_pgn_games(text);
    if (!games) return 0;

    for (const auto& game : *games) {
        const std::string written = chess::write_pgn(game);
        const auto back = chess::read_pgn(written);
        if (!back) std::abort();  // we wrote something we can't read
        if (back->moves.size() != game.moves.size() || back->result != game.result) std::abort();
        for (std::size_t i = 0; i < game.moves.size(); ++i) {
            if (!(back->moves[i].move == game.moves[i].move)) std::abort();
        }
    }
    return 0;
}

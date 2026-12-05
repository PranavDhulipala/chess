// Fuzz target: FEN parsing, and the move generator on whatever it accepts.
//
// Properties checked (a violation calls abort(), which the fuzzer reports):
//   - from_fen never crashes, whatever the bytes;
//   - an accepted position prints as a FEN that parses back to the same position;
//   - every legal move can be played, and the incremental hash stays right.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#include "core/position.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size > 256) return 0;  // a FEN is short; longer inputs only slow the fuzzer down
    const std::string_view text(reinterpret_cast<const char*>(data), size);

    const auto pos = chess::Position::from_fen(text);
    if (!pos) return 0;

    const std::string fen = pos->fen();
    const auto again = chess::Position::from_fen(fen);
    if (!again || again->fen() != fen) std::abort();  // round trip broken

    for (const auto& m : pos->legal_moves()) {
        const chess::Position next = pos->after(m);
        if (next.hash() != next.compute_hash()) std::abort();  // incremental hash out of sync
    }
    return 0;
}

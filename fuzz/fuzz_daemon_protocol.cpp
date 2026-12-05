// Fuzz target: the chess_analyzerd wire protocol (Linux only, like the daemon).
//
// The input is split into "reads" the way a socket might deliver it (the
// first byte picks the chunk size), fed through LineBuffer, and every
// complete line goes to parse_request. Properties checked:
//   - nothing crashes, whatever the bytes;
//   - LineBuffer reports overflow instead of buffering an endless line;
//   - accepted requests respect the protocol's limits.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <variant>

#include "daemon/protocol.hpp"
#include "security/bounded.hpp"

using namespace chess::daemon;

namespace {

void check(const Request& r) {
    if (const auto* a = std::get_if<AnalyzeRequest>(&r)) {
        if (a->multipv < 1 || a->multipv > 10) std::abort();
        if (a->movetime && (a->movetime->count() <= 0 || a->movetime->count() > 60000)) std::abort();
        if (a->fen.empty() || a->fen.size() > MaxFenLength) std::abort();
    } else if (const auto* b = std::get_if<BookRequest>(&r)) {
        if (b->fen.size() > MaxFenLength) std::abort();
    } else if (const auto* e = std::get_if<EvalRequest>(&r)) {
        if (e->fen.size() > MaxFenLength) std::abort();
    } else if (const auto* n = std::get_if<AnnotateRequest>(&r)) {
        if (n->move.size() < 4 || n->move.size() > 5 || n->fen.size() > MaxFenLength) std::abort();
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) return 0;
    const std::size_t chunk = 1 + data[0] % 64;
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);

    constexpr std::size_t max_line = 256;  // small, so the fuzzer reaches the limit
    LineBuffer buffer(max_line);
    while (!rest.empty()) {
        const auto piece = rest.substr(0, chunk);
        rest.remove_prefix(piece.size());
        buffer.append(piece);
        while (auto line = buffer.next_line()) {
            if (auto request = parse_request(*line)) check(*request);
        }
        if (buffer.overflowed()) {
            // The server answers "err request longer than ..." and closes.
            if (buffer.buffered() <= max_line) std::abort();
            return 0;
        }
        if (buffer.buffered() > max_line) std::abort();  // should have reported overflow
    }
    return 0;
}

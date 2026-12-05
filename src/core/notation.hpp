#pragma once
// Converting moves to and from text.
//   UCI notation: "e2e4", "e7e8q"  (what engines like Stockfish speak)
//   SAN notation: "e4", "Nf3", "exd6", "O-O", "e8=Q+", "Qxf7#"  (what humans write)

#include <optional>
#include <string>
#include <string_view>

#include "core/export.hpp"
#include "core/position.hpp"

namespace chess {

CHESS_CORE_API std::string to_uci(const Move& m);
// Track 13: castling in either UCI convention. chess960 = true: king takes
// its own rook ("e1h1", what engines with UCI_Chess960 speak); false: the
// king's two-square move ("e1g1"). Other moves are the same as to_uci(m).
// A Chess960 position stores castling king-takes-rook, so to_uci(m) of one
// already gives the 960 form; drops are "N@e4".
CHESS_CORE_API std::string to_uci(const Position& pos, const Move& m, bool chess960);
// Finds the legal move matching a UCI string, or nullopt if there is none.
CHESS_CORE_API std::optional<Move> parse_uci(const Position& pos, std::string_view uci);

// `pos` is the position *before* the move.
CHESS_CORE_API std::string to_san(const Position& pos, const Move& m);
// Accepts SAN with or without the check/mate/annotation suffix ("Nf3", "Nf3+", "e4!?").
CHESS_CORE_API std::optional<Move> parse_san(const Position& pos, std::string_view san);

// A text drawing of the board, White at the bottom.
CHESS_CORE_API std::string ascii_board(const Position& pos);

}  // namespace chess

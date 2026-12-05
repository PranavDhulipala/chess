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
// Finds the legal move matching a UCI string, or nullopt if there is none.
CHESS_CORE_API std::optional<Move> parse_uci(const Position& pos, std::string_view uci);

// `pos` is the position *before* the move.
CHESS_CORE_API std::string to_san(const Position& pos, const Move& m);
// Accepts SAN with or without the check/mate/annotation suffix ("Nf3", "Nf3+", "e4!?").
CHESS_CORE_API std::optional<Move> parse_san(const Position& pos, std::string_view san);

// A text drawing of the board, White at the bottom.
CHESS_CORE_API std::string ascii_board(const Position& pos);

}  // namespace chess

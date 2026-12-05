#pragma once
// Input validation for FEN: the first line of defence for text that comes
// from outside the program (a file, the clipboard, the network, a fuzzer).
//
// Two layers, both used by Position::from_fen:
//   check_fen_text  the *text*: length, characters, field count, counters.
//                   Cheap, runs before any parsing, bounds the work done.
//   check_position  the parsed *position*: things the move generator relies
//                   on (castling rooks where they should be, an en passant
//                   square that a pawn really just skipped, piece counts).
//
// Rule of thumb: reject early, say why, and never let a malformed input reach
// code that assumes a well-formed one. Every limit here is a named constant,
// so tests and the fuzzer can probe the edges.

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>

#include "core/export.hpp"
#include "core/position.hpp"

namespace chess {

// The longest real FEN is about 90 characters; anything much longer is not a
// FEN, and refusing it up front bounds the parser's work.
inline constexpr std::size_t MaxFenLength = 128;
// Halfmove clock and fullmove number: digits only, at most this many, so the
// values fit an int and can be incremented for a long time without overflow.
inline constexpr std::size_t MaxCounterDigits = 6;
inline constexpr int MaxPiecesPerSide = 16;
inline constexpr int MaxPawnsPerSide = 8;

using Validation = std::expected<void, std::string>;

CHESS_CORE_API Validation check_fen_text(std::string_view fen);
CHESS_CORE_API Validation check_position(const Position& pos);

}  // namespace chess

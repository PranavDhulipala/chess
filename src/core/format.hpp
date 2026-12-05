#pragma once
// std::format support for the chess types (track 1).
//
//   std::format("{}", piece)       "N"
//   std::format("{}", move)        "g1f3"        (UCI)
//   std::format("{}", position)    "rnbqkbnr/... w KQkq - 0 1"   (FEN)
//   std::format("{:b}", position)  an ASCII board
//   std::format("{}", bitboard)    an 8x8 grid of 'x' and '.'
//   std::format("{:x}", bitboard)  "0x0000284400442800"
//
// Why a separate header: <format> is heavy, and most files that use Move
// never format one. Include this where you need it.
//
// Note: Square is `using Square = int`, so there can be no formatter for it:
// std::formatter<int> already exists. That is exactly the argument for strong
// types (see Bitboard); for squares use square_name(s).

#include <algorithm>
#include <format>
#include <string_view>

#include "core/bitboard.hpp"
#include "core/notation.hpp"
#include "core/position.hpp"
#include "core/types.hpp"

// Shared parse(): accept "{}" or "{:c}" where c is one of `Allowed`.
namespace chess::detail {
template <char... Allowed>
struct OneLetterSpec {
    char spec = '\0';
    constexpr auto parse(std::format_parse_context& ctx) {
        auto it = ctx.begin();
        if (it != ctx.end() && *it != '}') {
            if (((*it != Allowed) && ...)) throw std::format_error("unknown format spec for a chess type");
            spec = *it++;
        }
        if (it != ctx.end() && *it != '}') throw std::format_error("format spec too long");
        return it;
    }
};
}  // namespace chess::detail

template <>
struct std::formatter<chess::Piece> : std::formatter<char> {
    auto format(chess::Piece p, std::format_context& ctx) const {
        return std::formatter<char>::format(chess::to_char(p), ctx);
    }
};

template <>
struct std::formatter<chess::Move> : std::formatter<std::string_view> {
    // BEGIN SOLUTION(track1): Format a Move as UCI ("e2e4", "e7e8q"), reusing the string_view formatter (so "{:>6}" works).
    auto format(const chess::Move& m, std::format_context& ctx) const {
        return std::formatter<std::string_view>::format(chess::to_uci(m), ctx);
    }
    // STUB auto format(const chess::Move&, std::format_context& ctx) const { return ctx.out(); }
    // END SOLUTION
};

template <>
struct std::formatter<chess::Position> : chess::detail::OneLetterSpec<'b'> {
    // BEGIN SOLUTION(track1): "{}" writes the FEN, "{:b}" the ASCII board; write straight into ctx.out().
    auto format(const chess::Position& pos, std::format_context& ctx) const {
        const std::string text = spec == 'b' ? chess::ascii_board(pos) : pos.fen();
        return std::ranges::copy(text, ctx.out()).out;
    }
    // STUB auto format(const chess::Position&, std::format_context& ctx) const { return ctx.out(); }
    // END SOLUTION
};

template <>
struct std::formatter<chess::Bitboard> : chess::detail::OneLetterSpec<'x'> {
    auto format(chess::Bitboard bb, std::format_context& ctx) const {
        if (spec == 'x') return std::format_to(ctx.out(), "{:#018x}", bb.bits());
        auto out = ctx.out();
        for (int rank = 7; rank >= 0; --rank) {
            for (int file = 0; file < 8; ++file) *out++ = bb.contains(chess::make_square(file, rank)) ? 'x' : '.';
            *out++ = '\n';
        }
        return out;
    }
};

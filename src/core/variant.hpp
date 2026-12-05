#pragma once
// Chess variants (track 13): the rule sets a Position can follow.
//
//   Standard       the normal rules (the default, and the fast path)
//   Chess960       random back rank; castling with king and rook on any file
//   KingOfTheHill  a king on d4, e4, d5 or e5 wins at once
//   ThreeCheck     the third check wins
//   Atomic         a capture explodes everything around it except pawns
//   Crazyhouse     captured pieces change sides and can be dropped back in
//
// Position carries its Variant as a one-byte member. Every rule difference
// sits behind one `if (variant_ != Variant::Standard)` test at the top of the
// functions that need it (generate, do_move, undo_move, in_check, ...), so a
// standard game pays for one well-predicted branch and nothing else. See
// docs/labs/track13.md for the perft speed before and after.

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/export.hpp"

namespace chess {

enum class Variant : std::uint8_t { Standard, Chess960, KingOfTheHill, ThreeCheck, Atomic, Crazyhouse };

inline constexpr std::array<Variant, 6> AllVariants{Variant::Standard,   Variant::Chess960, Variant::KingOfTheHill,
                                                    Variant::ThreeCheck, Variant::Atomic,   Variant::Crazyhouse};

// Short identifiers, as UCI engines name them ("UCI_Variant"): "chess",
// "chess960", "kingofthehill", "3check", "atomic", "crazyhouse".
CHESS_CORE_API std::string_view variant_id(Variant v);
// A name to show people: "King of the Hill", "Three-check", ...
CHESS_CORE_API std::string_view variant_name(Variant v);
// Accepts the identifiers above, the display names and a few common spellings
// ("standard", "960", "koth", "threecheck", "zh"), case-insensitively.
CHESS_CORE_API std::optional<Variant> parse_variant(std::string_view text);

// Why a variant game ended, beyond the standard reasons (see GameResult).
enum class VariantEnd : std::uint8_t {
    None,
    KingOfTheHill,  // a king reached the centre
    ThreeChecks,    // a side gave its third check
    KingExploded,   // atomic: a king was blown up
};
CHESS_CORE_API std::string_view to_string(VariantEnd e);

// The four centre squares of King of the Hill: d4, e4, d5, e5.
inline constexpr std::uint64_t HillSquares = (std::uint64_t{1} << 27) | (std::uint64_t{1} << 28) |
                                             (std::uint64_t{1} << 35) | (std::uint64_t{1} << 36);

}  // namespace chess

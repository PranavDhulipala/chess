# The public API of `chess_core`

`chess_core` (the rules of chess: positions, moves, games, notation, PGN) is
the library everything else builds on, and the one other people link against
(`find_package(chess)`, `chess::core`; track 3). This page says which parts of
it are **stable** (covered by the versioning promise in
[versioning.md](versioning.md)) and which are **internal** (may change in any
release, even a patch). If something is not listed as stable, it is internal.

Three tests keep this page honest:

| Check | What it enforces | Where |
|---|---|---|
| `api.core_headers_documented` | every header in `src/core/` is classified below, and nothing listed here is missing | `tests/api/check_api_docs.cmake` |
| `chess_core_header_check` (part of the build) | every header compiles on its own, included twice, with nothing before it | `tests/api/CMakeLists.txt` |
| `api.chess_core_symbols` (Linux, `-DCHESSCPP_SHARED=ON`) | `libchess_core.so` exports exactly the symbols in `tools/abi/chess_core.symbols`: nothing removed, nothing added by accident | `tools/abi_check.sh --strict` |

## Stable headers

Include these as `#include "core/<name>.hpp"` (build tree) or
`#include <core/<name>.hpp>` (installed package).

| Header | Stable API |
|---|---|
| `core/types.hpp` | `Color`, `PieceType`, `Piece`, `NoPiece`, `Square`, `NoSquare`, `file_of`, `rank_of`, `make_square`, `on_board`, `square_name`, `parse_square`, `to_char`, `piece_from_char`, `piece_letter`, `CastlingRights`, `MoveFlag`, `Move` |
| `core/position.hpp` | `Position` (all public members), `StartFen`, `GenType`, `UndoInfo` (opaque: pass it back to `undo_move`, don't read its fields), `PositionHash`, `std::hash<Position>` |
| `core/movelist.hpp` | `MoveList` (the fixed-capacity list `Position::generate` fills), `PackedMove` |
| `core/game.hpp` | `Game`, `GameResult`, `Outcome`, `EndReason`, `to_string(GameResult)` |
| `core/notation.hpp` | `to_uci`, `parse_uci`, `to_san`, `parse_san`, `ascii_board` |
| `core/variant.hpp` | `Variant`, `AllVariants`, `variant_id`, `variant_name`, `parse_variant`, `VariantEnd`, `to_string(VariantEnd)`, `HillSquares` (track 13: the variant API of `Position` is `variant()`, `from_fen(fen, variant)`, `start(variant)`, `chess960_start(n)`, `pocket`, `checks_given`, `variant_end`) |
| `core/pgn.hpp` | `PgnTag`, `PgnMove`, `PgnGame`, `PgnError`, `read_pgn`, `read_pgn_games`, `write_pgn`, `to_pgn`, `game_from_pgn`; **deprecated:** `to_game` (use `game_from_pgn`; removed in 1.0) |
| `core/perft.hpp` | `perft`, `perft_divide` |
| `core/validate.hpp` | `Validation`, `check_fen_text`, `check_position`, the limits `MaxFenLength`, `MaxCounterDigits`, `MaxPiecesPerSide`, `MaxPawnsPerSide` |
| `core/check.hpp` | `CHESS_CHECK(cond, message)`, `check_failed` |
| `core/format.hpp` | `std::formatter` for `Piece`, `Move`, `Position` (`{}` FEN, `{:b}` board), `Bitboard` (`{:x}`) |
| `core/export.hpp` | `CHESS_CORE_API` (and the template export macros): include it, never use it in your own code |

What "stable" covers, and what it doesn't:

- **Names, signatures and meaning** of the items above. Behaviour that the
  comments in the header promise (for example "returns an error for
  malformed FEN", "never allocates") is part of the API.
- **Not** the text of error messages (`from_fen`'s `std::string` error,
  `PgnError::message`, `to_string` of results): for humans and logs only.
- **Not** the exact `ascii_board` drawing or `write_pgn` line wrapping beyond
  what the PGN standard requires.
- **Not** private members, even though they are visible in the header.
  *But:* `Position`, `Game` and `PgnGame` are exported classes with inline
  accessors, so their **size and layout are part of the ABI** of the shared
  library. Changing a private member of `Position` is source-compatible and
  ABI-breaking: it needs a new SOVERSION (see versioning.md). We accept this
  for `Position` (a hot value type: no pimpl, see
  [ADR-0002](ADR-0002-pimpl-for-library-classes.md)).

## Internal headers

Installed (other headers include them, and the tests use them), but **no
compatibility promise**. Don't use them from outside this repository.

| Header | Why it is internal |
|---|---|
| `core/bitboard.hpp` | `Bitboard` and the attack tables are how the move generator works today. The `std::formatter<Bitboard>` in `format.hpp` is the only stable way to look at one. |
| `core/zobrist.hpp` | The hashing keys. `Position::hash()` is stable as "a 64-bit hash of the position"; its exact values may change. |
| `core/move_query.hpp` | Track 1 range helpers (`captures`, `moves_of`, `sorted_san`, `order_moves`, material counts). Teaching code; may be reshaped by later tracks. |

Also internal, wherever they appear:

- anything in a `detail` namespace (`chess::detail::OneLetterSpec`);
- the PGN tokenizer, `chess::pgn::tokenize` and its token types in
  `core/pgn.hpp`: public only so it can be tested on its own;
- `Position`'s private helpers and the explicit template instantiations of
  `Position::generate` (exported for technical reasons, see `export.hpp`).

## Exported symbols (the shared build)

`chess_core` is compiled with `-fvisibility=hidden`
(`CXX_VISIBILITY_PRESET hidden`, `VISIBILITY_INLINES_HIDDEN`), so a symbol
reaches `libchess_core.so`'s dynamic symbol table only if `CHESS_CORE_API`
marks it, on a free function or on a class (then every non-inline member is
exported). On Windows, the same macro is `__declspec(dllexport/dllimport)`.
See [ADR-0004](ADR-0004-symbol-visibility-and-export-policy.md).

The list of exports is committed: `tools/abi/chess_core.symbols`. The test
`api.chess_core_symbols` compares the built library against it with
`tools/abi_check.sh --strict`:

- a symbol **missing** from the library is a break (someone removed or
  changed a public function): fix the code, or it's a MAJOR release;
- a symbol **new** in the library fails too, until you add it to the
  baseline in the same commit. A new export should be a decision, not an
  accident (a helper that lost its `static`, a class that gained
  `CHESS_CORE_API`).

Regenerate the baseline (Linux, shared build) after an intended change:

```bash
cmake --preset linux-gcc-shared && cmake --build --preset linux-gcc-shared --target chess_core
tools/abi_check.sh --dump --filter '^((vtable|typeinfo|typeinfo name|VTT) for |[a-z_]+ )?chess::' \
    build/linux-gcc-shared/libchess_core.so > tools/abi/chess_core.symbols
git diff tools/abi/chess_core.symbols   # review: only the change you meant?
```

The filter keeps our own symbols (`[a-z_]+ ` allows the return type that
demangled template instantiations carry: `void chess::Position::generate<...>`).
Note that private members of an exported class are exported too
(`Position::put`, `generate_pseudo_legal`): inline public members may call
them, so they are part of the ABI even though they are not part of the API.
GCC also exports weak instantiations of
standard-library templates used by our code (`std::vector<chess::Move>::...`):
those come from libstdc++'s headers, are identical in every program that uses
them, and are not our API.

## Using it

```cpp
#include "core/game.hpp"
#include "core/notation.hpp"
#include "core/pgn.hpp"

auto pgn = chess::read_pgn(text);               // std::expected<PgnGame, PgnError>
if (!pgn) return report(chess::to_string(pgn.error()));
chess::Game game = chess::game_from_pgn(*pgn);  // not to_game: deprecated
for (const chess::Move& m : game.position().legal_moves()) std::puts(chess::to_uci(m).c_str());
```

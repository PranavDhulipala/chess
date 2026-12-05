# Track 1 · Modern C++: the language and the standard library

**You will build** the parts of the chess core that show the language at
work: attack tables the compiler computes, move generation chosen at compile
time, `std::format` support for the chess types, ranges pipelines over moves,
and a complete **PGN reader and writer** (the file format every chess
database speaks).

**You will learn** value semantics and the rule of zero, strong types,
`constexpr` / `consteval` / `static_assert`, templates with `if constexpr`,
concepts, ranges and views (and their lifetime traps), `std::span` and
`std::string_view`, custom `std::formatter`s, `std::variant` + `std::visit`,
error handling with `std::expected`, and a good spread of containers and
algorithms.

```text
python tools/make_exercise.py --track 1 --out ../track1
```

## Background

- **Value types.** `Position` is copied freely (the GUI keeps one per move,
  the search makes one per node). It owns no resources, so it needs no
  destructor, copy or move written by hand: the *rule of zero*. The tests
  check this with type traits (`is_trivially_copyable`, `is_nothrow_move_constructible`)
  and `operator== = default`.
- **Strong types.** `Square` is `using Square = int`, kept for API
  compatibility (the Qt app does arithmetic on it). That costs us: an `int`
  can be passed where a square is expected, and there can be no
  `std::formatter<Square>` because `std::formatter<int>` already exists.
  `Bitboard` (`src/core/bitboard.hpp`) shows the alternative: a class around a
  `std::uint64_t` with `explicit` construction, the operators that make sense,
  defaulted `<=>`, zero runtime cost (`static_assert(sizeof(Bitboard) == 8)`),
  and an iterator so `for (Square s : bb)` works.
- **Compile time.** A `consteval` function can only run inside the compiler.
  The knight, king and pawn attack tables are built that way, and checked
  with `static_assert`: if they were wrong, the program would not compile.
- **`if constexpr`** discards the branches that don't apply when a template
  is instantiated. `Position::generate<GenType::Captures>` contains no test
  for "are we generating quiets?" at all.
- **Concepts** name requirements: `MoveSink` is "anything with
  `push_back(Move)`", so `append_legal_moves` accepts a `std::vector`, a
  `MoveList` or a `std::pmr::vector`, and rejects a `std::set` with a readable
  error.
- **Views don't own.** `std::span`, `std::string_view` and range views point
  at someone else's data. `captures(pos, pos.legal_moves())` would filter a
  vector that dies at the end of the statement; the rvalue overload is
  `= delete`d so that line does not compile. The PGN tokenizer returns
  `string_view`s into your text: the same rule applies.
- **`std::variant` + `std::visit`.** A PGN token is one of seven types. The
  parser is a class with one `operator()` per token type; `std::visit` calls
  the right one, and forgetting a type is a compile error, not a runtime bug.
- **Errors as values.** Parsing user input fails often and normally, so
  `from_fen` and `read_pgn` return `std::expected<T, Error>` (the PGN error
  carries a line number). Exceptions stay for the truly exceptional
  (`std::bad_alloc`). Note: MSVC 19.34 lacks the C++23 monadic operations
  (`and_then`, `transform`) on `std::expected`; GCC 14 has them.

## Steps

Build and run `ctest --preset local -L track1` (or `language_tests`
directly) after each step.

1. **Attack tables** (`src/core/bitboard.hpp`): `leaper_attacks` loops over
   squares and steps, setting on-board targets. Then the `static_assert`s:
   pick entries you can check by hand (a knight on a1, on e4; a king in a
   corner; pawns). Tests: `CompileTime.*`. Until this works the whole core is
   broken (the move generator uses the tables); that's expected.
2. **`wanted<T>`** (`src/core/position.cpp`): with `if constexpr`, decide
   whether a capture / non-capture belongs in a `GenType::T` list. Tests:
   `Templates.*`.
3. **Formatters** (`src/core/format.hpp`): `Move` reuses
   `std::formatter<std::string_view>` so width and alignment work for free;
   `Position` parses its own `{:b}` spec. Tests: `Format.*`.
4. **Ranges** (`src/core/move_query.hpp`): `captures` (a `filter` view),
   `uci_strings` (a `transform` view collected into a vector), and
   `order_moves` (MVV-LVA with `std::ranges::stable_sort` and a projection).
   Tests: `Ranges.*`, `Algorithms.*`.
5. **PGN tokenizer** (`src/core/pgn.cpp`): `Lexer::tag_pair` (escapes!) and
   `Lexer::symbol` (move number, result or move, plus `!?` suffixes as NAGs).
   Tests: `PgnTokenizer.*`.
6. **PGN parser**: one `operator()` per token type. Variations are counted
   and skipped; moves are parsed with `parse_san` against the current
   position; a `FEN` tag changes the start position. Tests: `PgnReader.*`.
7. **PGN writer**: `movetext_words` numbers the moves (`12.` before White,
   `12...` before Black at the start or after a comment). Tests:
   `PgnWriter.*`, `PgnRoundTrip.*`.

## Definition of done

- `ctest --preset local -L track1` passes, and so does everything else
  (`ctest --preset local`): the refactor didn't break the rules.
- The build is warning-free (`/W4`, `-Wall -Wextra -Wpedantic`).
- Uncommenting `captures(pos, pos.legal_moves())` fails to compile, and you
  can explain why that's a feature.
- `read_pgn` → `write_pgn` → `read_pgn` gives the same game for every PGN
  you try (download a few from a chess site and try them).

## Labs

1. **Strong `Square`.** Sketch what turning `Square` into
   `enum class Square : std::uint8_t` would change (the loops `for (Square s =
   0; s < 64; ++s)`, indexing, the Qt signals). Write down the migration plan
   you'd use on a large codebase (a transition period with both, a
   formatter, deprecations).
2. **Compile-time cost.** Measure the build time of `bitboard.hpp`'s tables
   (MSVC: `/d1reportTime`; GCC/Clang: `-ftime-trace` with Clang). Then make
   the tables 10× bigger (e.g. add a table of rays). When is computing at
   compile time the wrong trade?
3. **Dangling view.** Store `captures(pos, moves)` in a variable, let
   `moves` go out of scope, and iterate the view. Run it under
   AddressSanitizer (see `docs/labs/track02.md`) and read the report.

Write a short note on each in `docs/notes/track01.md`.

## Interview questions this track answers

- What is the rule of zero? When do you need the rule of five instead?
- What's the difference between `constexpr` and `consteval`? When does a
  `constexpr` function run at compile time?
- How does `if constexpr` differ from a plain `if` in a template?
- What problem do concepts solve compared to SFINAE?
- Why is returning a `std::string_view` (or a view) from a function
  dangerous? How do you make the dangerous call not compile?
- `std::variant` vs inheritance with virtual functions: when do you pick each?
- Exceptions, error codes or `std::expected`: which would you use in a
  parser, in a constructor, in a hot loop? Why?
- How do you make your own type work with `std::format`?

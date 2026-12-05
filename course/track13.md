# Track 13 · Game modes, variants and practice

**You will build** five chess variants inside the core (Chess960, King of
the Hill, Three-check, Atomic, Crazyhouse) without slowing standard chess
down, teach both engines which variants they play, and the app logic for
practice scenarios with goals, handicap games, time controls and a timed
puzzle run.

**You will learn** how to extend a hot data structure without paying for it
on the common path (`[[unlikely]]` branches, state kept out of the way,
measuring before and after), how perft proves move generators correct
against published numbers, composable rule objects (goals), and how to keep
asynchronous engine callbacks safe (generations and alive tokens).

```text
python tools/make_exercise.py --track 13 --out ../track13
```

## Background

- **Perft** counts the leaf nodes of the legal-move tree to a fixed depth.
  Two correct generators always agree, so published counts catch almost
  every rules bug. The variant counts in `tests/variant_tests.cpp` come from
  python-chess (`examples/perft/*.perft`) and Fairy-Stockfish
  (`tests/perft.sh`); each case names its source.
- **One position type, several rule sets.** `Position` keeps a `Variant`
  tag. The standard code path is untouched; every variant rule sits behind
  `if (variant_ != Variant::Standard) [[unlikely]]` and lives in
  `src/core/position_variant.cpp`. The rest of the program (search, notation,
  games) asks the position instead of knowing the rules.
- **Chess960 castling** is stored as *king takes own rook*: the move's
  target is the rook's square (white short castling from the standard start
  is `e1h1`). That one encoding handles every start position, including a
  king or rook already on its target square. `to_uci(pos, m, true)` prints
  it that way for 960 engines; `to_uci(pos, m, false)` prints the usual
  `e1g1`.
- **Crazyhouse drops** are moves with `from == to`, the piece type in the
  promotion field and `MoveFlag::Drop`, so `Move` keeps its size. A
  crazyhouse position can have 300 legal moves, so `MoveList` holds 512.
- **Atomic** captures explode: the capturer and every non-pawn neighbour
  vanish. Legality is about kings surviving, not about check.
- **Engines per variant**: `IEngine::supports(Variant)`. Stockfish plays
  standard and Chess960 (`setoption name UCI_Chess960`); our own engine
  plays everything (terminal checks and small eval terms in
  `src/search/variant_eval.cpp`, working with PeSTO and with NNUE).
- **Goals** are data: a `Goal` is a kind plus parameters, `AllOf` combines
  them, and a `GoalTracker` updates after each half-move. Scenarios live in
  `data/scenarios.json`; the scenario check plays every one against
  Stockfish so a broken scenario fails a test, not a learner.

## Steps

Do them in order. After each step, build and run `ctest -L track13`
(or `variant_tests` / `practice_tests` directly) and watch more tests pass.

1. **Chess960 FEN castling** (`src/core/position_variant.cpp`): read
   `KQkq` (outermost rook, X-FEN) and file letters (`HFhf`, Shredder-FEN)
   into castling rights plus the rook squares. Tests: `VariantFen.*`.
2. **960 castling moves**: both paths clear apart from the king and that
   rook; no square the king crosses or lands on attacked. Tests:
   `Chess960.*`, `Chess960/VariantPerft.*`.
3. **Three-check**: count checks in `do_move`, restore them in `undo_move`,
   keep the hash in step. Tests: `ThreeCheck.*`, `VariantHash.*`.
4. **Atomic explosions and legality**: blow up the neighbours (remember
   them for undo), then decide legality by king survival. Tests: `Atomic.*`.
5. **Crazyhouse**: captured pieces go to the pocket (promoted ones as
   pawns), drops come out of it, no pawns on the back ranks. Tests:
   `Crazyhouse.*`, `Crazyhouse/VariantPerft.*`.
6. **Is it trapped?** (`src/app/practice.cpp`, `is_trapped`): threatened now,
   and every move lands on a threatened square unless it wins as much.
7. **The trap-a-piece goal**: follow the piece as it moves; achieved on
   capture or trap, failed on a loss or the move limit. Tests: `Goal.*`.
8. **The practice opponent** (`PracticeController::opponent_turn`): ask the
   engine in the scenario's variant at its level; the callback only posts
   the move back, tagged with the generation. Tests: `PracticeController.*`.
9. **`HandicapBuilder::build`** (`src/app/handicap.cpp`): remove the pieces,
   keep only valid castling rights, let `from_fen` judge. Tests: `Handicap.*`.
10. **`PuzzleRun::play`** (`src/app/puzzle_run.cpp`): correct, solved, or a
    strike; three strikes or the clock end the run. Tests: `PuzzleRun.*`.

Set `CHESSCPP_STOCKFISH` (the `local` preset does) so the Stockfish tests and
the scenario check run.

## Definition of done

- `variant_tests` passes: every perft case, hashing, FEN round trips, and the
  engine tests (each variant's win in one, with PeSTO and NNUE).
- `practice_tests` passes, including
  `ScenarioCheck.EveryEngineScenarioIsAchievableAgainstItsOpponent`.
- Standard perft numbers and the `chesscpp_engine bench` node count are
  unchanged, and perft speed is within noise of the baseline.
- `variant_tests` is clean under AddressSanitizer on Linux
  (`--preset linux-gcc-asan`).

## Labs

1. **Measure the cost.** Build `chess_perft` and `chess_bench` from the
   commit before your variant work, then from yours. Alternate the runs
   (base, new, base, new) and compare `chess_perft 6` and `BM_PerftAfter`.
   Then remove the `[[unlikely]]` hints, or move a variant check out of its
   branch into the common path, and measure again. Was it measurable?
2. **Find a bug with perft divide.** Break one rule on purpose (let a
   crazyhouse pawn drop onto the first rank, or forget to restore an
   exploded rook). Which perft case fails? Use a divide (per-move counts)
   against a reference engine to find the move that differs.
3. **Make a scenario fail.** Add a scenario to `data/scenarios.json` whose
   goal can't be reached (a trap where the piece can escape). Run the
   scenario check and read its output. How would you find, with an engine,
   the move that makes a trap work?

Write the results in `docs/labs/track13.md`.

## Interview questions this track answers

- How do you add a feature to a hot path without slowing the common case,
  and how do you prove you didn't?
- What does perft test, and why are published numbers worth more than your
  own unit tests?
- How would you model rules that combine (goals, variants) without a class
  per combination?
- An engine callback arrives after the user restarted the exercise. How do
  you stop it from playing a move in the new game?

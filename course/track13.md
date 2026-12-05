# Track 13 · Game modes, variants and practice

**You will build** five chess variants inside the core (Chess960, King of
the Hill, Three-check, Atomic, Crazyhouse) without slowing standard chess
down, teach both engines which variants they play, and the app logic for
practice scenarios with goals, handicap games, time controls and a timed
puzzle run. Part 2 puts it on screen: a New game dialog, a handicap editor,
crazyhouse pockets you can drop from, and a Practice tab.

**You will learn** how to extend a hot data structure without paying for it
on the common path (`[[unlikely]]` branches, state kept out of the way,
measuring before and after), how perft proves move generators correct
against published numbers, composable rule objects (goals), and how to keep
asynchronous engine callbacks safe (generations and alive tokens). In part 2:
keeping screen logic testable without a window (the widget only binds a
Qt-free model), routing work to whichever engine can do it, and drag and
drop between widgets.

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

## Part 2: the screens

Part 1 has no widgets. Part 2 binds it to the Qt app, and keeps every decision
in `src/app` where a GoogleTest can reach it (`play_modes_tests`, label
`track13`). The widgets in `src/ui` only show what the models say.

| Screen | Model (Qt-free, tested) | Widget |
| --- | --- | --- |
| New game dialog | `NewGameOptions`, `plan_game`, `choose_engine` (`app/new_game.hpp`) | `NewGameDialog` |
| Handicap editor | `HandicapDraft` (`app/new_game.hpp`) | the small board in `NewGameDialog` |
| Pockets, drops, 960 castling clicks | `pocket_slots`, `drop_targets`, `moves_between` (`app/board_input.hpp`) | `PlayerBar`, `BoardWidget` |
| Practice tab | `PracticeController`, `group_scenarios`, `practice_progress` (`app/practice_view.hpp`) | `PracticePanel` |
| Puzzle run | `PuzzleRun`, `PuzzleRunScore` | `PracticePanel` (page 3) |
| Coach in every variant | `VariantRouter` (`app/variant_router.hpp`) | `MainWindow` |

What the screens do:

- **New game** (Game → New game…, Ctrl+N): variant (a Chess960 number or
  random), side (White, Black, Random), time control (bullet to classical
  presets, or custom minutes plus increment, or untimed), opponent and
  strength. If Stockfish can't play the variant, the dialog says so and our
  engine plays it. Playing Black flips the board and the engine moves first.
  The last choice is stored (`newgame/*` in the settings). Rematch (Ctrl+R)
  starts the same setup again.
- **Handicap**: a preset (queen, rook, knight, two pieces, pawn and move), or
  click the computer's pieces off the small board. `plan_game` checks the
  result before Start is enabled.
- **Variants on the board**: the bars above and below the board show each
  side's crazyhouse pocket (click a piece then a square, or drag it), the
  three-check counters, and a one-line rule reminder. The KotH centre is
  tinted. In Chess960 you castle by moving the king onto its rook (or onto
  its target square). Each variant ending has its own game-over message.
- **Practice tab**: scenarios grouped by category, each with its text and
  goal. While you play: moves left, and the verdict (reached, or not reached
  and why). Hint, Retry, Next. Opening traps are fixed lines.
- **Puzzle run**: N minutes, score, streak, best streak; the run ends when
  time is up or after three strikes.

### Steps (part 2)

11. **`choose_engine`** (`src/app/new_game.cpp`): keep the preferred engine
    if it plays the variant, else ours, with the reason. Tests: `ChooseEngine.*`.
12. **`HandicapDraft::toggle`**: only the giver's pieces, never the king;
    store squares in White's terms. Tests: `HandicapDraft.*`.
13. **`plan_game`**: mode, validation, side, start position, engine. Tests:
    `PlanGame.*`, `NewGameOptions.*`.
14. **`VariantRouter::route`** (`src/app/variant_router.hpp`). Tests:
    `VariantRouter.*`.
15. **`drop_targets` and `moves_between`** (`src/app/board_input.cpp`): what
    a click on the board means in crazyhouse and Chess960. Tests: `BoardInput.*`.
16. **`practice_progress` and `PuzzleRunScore::record`**
    (`src/app/practice_view.cpp`). Tests: `PracticeView.*`, `PuzzleRunScore.*`.

Then look at the result:

```text
ChessCpp --screenshot black.png --side black                  # flipped, the engine has moved
ChessCpp --screenshot zh.png --variant crazyhouse --opponent own --moves e2e4,d2d4,f1c4
ChessCpp --screenshot koth.png --variant koth --time 3+2
ChessCpp --screenshot dialog.png --handicap knight --new-game-dialog
ChessCpp --screenshot drop.png --practice crazyhouse-drop-mate --moves R@a8
ChessCpp --screenshot run.png --puzzle-run 3 --moves b5c7
```

### Definition of done (part 2)

- `play_modes_tests` passes, and `ctest -L track13` passes as a whole.
- Every screenshot above shows what its comment says: the pockets have the
  captured pieces, the practice verdict appears, the puzzle run counts.
- The app still runs without Stockfish (`--no-stockfish`): every variant is
  played and coached by our engine.
- No new warnings; `ui → app → engine → core` holds (nothing in `src/app`
  includes Qt).

### Labs (part 2)

4. **Who coaches crazyhouse?** Start a crazyhouse game and watch the eval
   bar. Which engine produced it? Trace a request from `refreshEval` through
   `GameController`, the `VariantRouter` and into the engine. Why must the
   analysis cache key include the variant? (Hint: an atomic FEN reads
   exactly like a standard one.)
5. **Drag and drop across widgets.** The pocket starts a `QDrag` with a
   custom MIME type and the board accepts it. What happens if you drop onto
   a square where the drop is illegal? Onto another application? Change the
   MIME type on one side only and see what breaks.
6. **Make a scenario fail on purpose.** Play
   `--practice trap-bishop-a2 --moves h2h3,h3h4,h4h5`: what reason does the
   verdict give? Where in the goal code does that text come from?

## Interview questions this track answers

- How do you add a feature to a hot path without slowing the common case,
  and how do you prove you didn't?
- What does perft test, and why are published numbers worth more than your
  own unit tests?
- How would you model rules that combine (goals, variants) without a class
  per combination?
- An engine callback arrives after the user restarted the exercise. How do
  you stop it from playing a move in the new game?
- How do you test a dialog's logic without opening a window?
- Two engines each play some variants. Where do you put the decision of who
  plays what, so neither the UI nor the engines need to know?
- A cache keyed by FEN starts returning wrong answers after you add
  variants. Why, and what is the fix?

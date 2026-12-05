# Track 9 · Your own engine

**You will build** ChessCpp's own chess engine (`src/search/`, library
`chess_search`): an iterative-deepening alpha-beta search with principal
variation search, quiescence search, move ordering, null-move pruning and
late-move reductions; a lock-free transposition table shared by several
search threads (Lazy SMP); time management; a tapered evaluation behind an
interface; the UCI protocol (`chesscpp_engine`, which any chess GUI can
load); an in-process `OwnEngine` that the Qt app can play against; and
`chess_match`, a match runner whose SPRT statistics decide whether a change
made the engine stronger.

**You will learn** game-tree search and why move ordering is everything,
hashing and hash tables under concurrency (a data race made harmless by a
checksum, relaxed atomics), thread-level parallelism without locks or work
splitting, measuring performance (nodes, nps, time to depth) separately from
measuring *results* (Elo), and the statistics of A/B tests: confidence
intervals and the sequential probability ratio test.

```text
python tools/make_exercise.py --track 9 --out ../track9
```

## The pieces

| File | Role |
|---|---|
| `src/search/score.hpp` | score constants; how mates are encoded |
| `src/search/evaluator.*` | `Evaluator` interface; `PestoEvaluator` (tapered piece-square tables) |
| `src/search/tt.*` | `TranspositionTable`: 64-byte buckets, XOR-checked lock-free slots, replacement, mate-score adjustment |
| `src/search/time_manager.*` | `Limits` (what `go` asked for), `plan_time` (soft and hard limits) |
| `src/search/search.*` | `Search` (threads, the shared table, the stop flag), `Worker` (one thread's negamax, quiescence, ordering, iterative deepening) |
| `src/search/uci_server.*` | the engine side of UCI |
| `src/search/own_engine.*` | `OwnEngine`: the search behind the app's `IEngine` (library `chess_own_engine`) |
| `src/match/sprt.*` | Elo from W/D/L, error bars, SPRT log-likelihood ratio and bounds |
| `src/match/match.*` | playing games between two `IEngine`s, openings, adjudication, concurrency |
| `apps/chesscpp_engine.cpp` | the UCI program (`chesscpp_engine bench` prints nodes and nps) |
| `apps/chess_match.cpp` | the match runner CLI |
| `data/match_openings.txt` | 32 balanced openings for matches |

Dependencies: `chess_search` uses only `chess_core`. `chess_own_engine` joins
it with `chess_engine` (the `IEngine` interface); `chess_match_lib` uses only
`IEngine`, so it can pit any two engines against each other.

## Background

- **Negamax.** A position's value for the side to move is the maximum over
  its moves of *minus* the value of the resulting position for the opponent.
  One function, no separate min and max.
- **Alpha-beta.** Search with a window `(alpha, beta)`: alpha is what we are
  already guaranteed elsewhere, beta what the opponent is guaranteed. Once a
  move scores `>= beta` the opponent will never allow this position: stop
  (a *cutoff*). With perfect move ordering alpha-beta visits about the
  square root of the nodes minimax does, so **ordering is the whole game**.
- **Iterative deepening.** Search depth 1, 2, 3, ... Each iteration fills the
  transposition table and the history tables, so the next one orders its
  moves almost perfectly, and when time runs out you have the result of the
  last finished depth.
- **PVS.** After the first move, assume the rest are worse and *prove* it
  with a null window `(alpha, alpha + 1)`, which is much cheaper. Only if a
  move surprises us, search it again with the full window.
- **Quiescence.** Stopping at a fixed depth in the middle of an exchange
  gives nonsense (the *horizon effect*: "I take your queen" without seeing
  the recapture). At depth 0, keep searching captures only until the
  position is quiet. The side to move may also "stand pat" (decline to
  capture), so the static evaluation is a lower bound.
- **Move ordering.** TT move first (the best move from an earlier search),
  then captures by MVV-LVA (most valuable victim, least valuable attacker),
  then *killers* (quiet moves that caused a cutoff at the same ply in a
  sibling), then the *history* score (how often a quiet move caused cutoffs
  anywhere).
- **Pruning and reductions.** *Null-move pruning*: if we could pass and the
  opponent, searched to a reduced depth, still can't get below beta, a real
  move will be at least as good: cut off. Wrong in zugzwang, so not in pawn
  endgames or in check. *Late-move reductions*: with good ordering, moves
  late in the list rarely matter; search them shallower and re-search only
  if they beat alpha.
- **Transposition table.** Many move orders reach the same position. Key it
  by the Zobrist hash (track 2) and store the best move, score, depth and
  bound. The bound matters: after a cutoff we only know `score >= beta`
  (lower bound); after a fail-low only `score <= alpha` (upper bound). Read
  the long comment at the top of `tt.hpp`: buckets, replacement, collisions,
  mate scores and the lock-free XOR trick.
- **Lazy SMP.** N threads search the same root at once, sharing only the
  table. No work splitting, no locks. It works because the table turns one
  thread's work into the others' cutoffs and move ordering, and because
  helpers start at different depths so they don't duplicate each other.
- **Evaluation.** PeSTO: material and a piece-square table per piece, one set
  for the middlegame and one for the endgame, blended by the material left
  (the *game phase*). The search knows only the `Evaluator` interface;
  track 10 drops in a neural network (NNUE) the same way.
- **Elo and SPRT.** Nodes per second and time to depth measure speed; only
  games measure strength. A match result W/D/L gives a score, a score gives
  an Elo difference (`E = 1/(1 + 10^(-d/400))`), and the per-game variance
  gives an error bar. The **SPRT** keeps a running log-likelihood ratio of
  "the change gains `elo1`" against "it gains `elo0`" and stops as soon as
  the evidence crosses a bound: few games for a big change, many for a small
  one, with known error rates. Read `sprt.hpp`.

## Steps

Do them in order. After each step, build and run `ctest --preset local -L track9`
(or `search_tests` directly, with `--gtest_filter=TT.*` etc.) and watch more
tests pass. `chesscpp_engine bench` is your speed check after each search
change: same node count = same search; nps = speed.

1. **Evaluation** (`PestoEvaluator::evaluate`, `evaluator.cpp`): loop over
   the board, sum the folded middlegame and endgame tables and the phase;
   blend; flip the sign for Black to move. Tests: `Eval.*` (the start
   position is 0; colour-flipped positions evaluate the same).
2. **Mate scores in the TT** (`score_to_tt`, `score_from_tt`, `tt.hpp`):
   store "mate in N from this node", return "mate in N from the root".
   Test: `TT.MateScoresAreStoredRelativeToTheNode`.
3. **TT probe and store** (`tt.cpp`): accept a slot only if
   `check ^ data == key`; in `store`, reuse the position's own slot or an
   empty one, otherwise replace the least valuable (shallow, old). Write data
   first, then the check word. Tests: `TT.*`, including the four-thread
   `ConcurrentWritersNeverProduceATornEntry`.
4. **Time** (`plan_time`, `time_manager.cpp`): movetime uses everything
   (minus overhead); a clock gives a base share (time / moves to go +
   most of the increment) as the soft limit and a few times that, capped
   at half the clock, as the hard limit. Tests: `Time.*`.
5. **Move ordering** (`Worker::score_moves`): the score bands are given.
   Tests: `Search.EveryFeatureSavesNodes` (the "no ordering" count must be
   far higher than "all").
6. **Quiescence** (`Worker::qsearch`): stand pat, captures best-first;
   in check, all evasions (and mate if there are none). Tests:
   `Search.QuiescenceAvoidsTheHorizonEffect`, `Search.WinsMaterial`.
7. **The main search** (`Worker::negamax`), in three blocks:
   1. probe the TT for its move and, outside PV nodes, a cutoff;
   2. the move loop: first move with the full window, later ones with LMR
      and a PVS null window, re-searching when needed;
   3. on a quiet cutoff, `update_quiet_stats` (killers, history with gravity).
   Tests: `Search.MateIn*`, `Search.FindsAPerpetualCheck`,
   `Search.SingleThreadedNodeCountsAreDeterministic`.
8. **Null-move pruning** (in `negamax`): conditions, `do_null_move`, reduced
   null-window search, cutoff. Test: `Search.EveryFeatureSavesNodes`.
9. **Iterative deepening** (`Worker::run`): depths 1, 2, ...; keep only
   finished iterations; report `Info`; stop on the soft limit or a proven
   mate. Tests: `Search.InfoIsReportedForEveryDepth`, `Time.*`.
10. **Lazy SMP** (`Search::go`): start helpers as `std::jthread`s, run the
    main worker on the calling thread, raise the stop flag, join, take the
    deepest result. Tests: `LazySmp.*`.
11. **UCI** (`UciServer::set_position`): `startpos` or `fen` + moves, and
    the history of keys for repetitions. Tests: `Uci.*`, including
    `ChesscppEngineWorksWithUciEngine`, where the track 4 client drives the
    real program over pipes.
12. **SPRT** (`sprt_llr`, `sprt.cpp`). Tests: `Sprt.*`.

Then play: `ChessCpp --opponent own` (or set `CHESSCPP_OPPONENT=own`) puts
your engine in the app as the opponent; the level menu still works (levels
become depth limits). Or load `chesscpp_engine` into any UCI GUI.

## Definition of done

- `search_tests` passes (`ctest -L track9`), also under ThreadSanitizer on
  Linux (`-fsanitize=thread`; the TT uses relaxed atomics, so there is no
  data race to report).
- `chesscpp_engine bench` gives the same node count on every run and every
  platform; record its nps.
- At least two features are proven by a match: an SPRT that accepts H1, with
  the numbers in `docs/labs/track09.md`.
- The engine plays a full game in the Qt app.

## Labs

1. **Every feature must earn its place.** Pick two features (the
   `chess_match` player spec switches them off: `own,lmr=0`, `own,nmp=0`,
   `own,tt=0`, `own,killers=0,history=0` ...) and run
   `chess_match --a own --b own,<feature>=0 --sprt 0 10 --concurrency 8 --movetime 40`.
   Record W/D/L, Elo ± error and the LLR at the stop. Also count nodes to a
   fixed depth with and without the feature (`setoption name LMR value
   false` + `go depth 10` in `chesscpp_engine`). Is fewer nodes always more
   Elo?
2. **Race tolerance.** In `TranspositionTable::store`, write `key` instead of
   `key ^ data` into the check word (and compare `check == key` in `probe`).
   Run `TT.ConcurrentWritersNeverProduceATornEntry` until it fails. Explain
   the interleaving that produced the bad entry, and why the XOR version
   can't return it. Why are relaxed atomics enough, and why not plain
   `uint64_t` (what does the C++ memory model say about racing plain
   accesses, even if x86 never tears an aligned 64-bit store)?
3. **Lazy SMP scaling.** Time to depth 12 on a few positions with 1, 2, 4
   and 8 threads (`setoption name Threads value N`, `go depth 12`). Also
   play 4 threads against 1 at a fixed movetime. Which grows faster with
   threads, nps or strength? Why?
4. **Calibration.** Play your engine against Stockfish at a low
   `Skill Level` (`--b uci=<stockfish>,skill=3`) to put a rough rating on
   it. Why is this only a rough anchor?
5. **Mate-score bug.** Make `score_to_tt` / `score_from_tt` return the score
   unchanged. Which tests fail, and what does the engine print for
   `go depth 10` in a mate-in-3 position? Explain the wrong distances.

Write a short note on each in `docs/labs/track09.md`.

## Interview questions this track answers

- Why does alpha-beta's efficiency depend on move ordering? What is the best
  case?
- What is the horizon effect, and how does quiescence search fix it?
- What does a transposition table store, and why does it need bounds and
  not just scores? How do you handle mate scores in it?
- How can several threads share a hash table without locks? What can go
  wrong, and why is it acceptable here?
- What is Lazy SMP, and why does it scale despite doing "redundant" work?
- How do you know a change made your program better, not just different?
  What does an SPRT give you that a fixed number of games doesn't?
- How would you design time management for a game clock with increment?

# Track 13 labs: game modes, variants and practice

A worked version of the track-13 lab write-ups. Numbers are from the
reference PC (Windows 11, MSVC 19.34, Release, 16 logical cores) unless
marked Linux (WSL Ubuntu 24.04, GCC 14). Other builds were running on the
machine at the same time, so treat differences of a few percent as noise.

## 1. Measure the cost

*Base* is `main` before the variant work (1666159); *new* is the track-13
branch. Both are Release builds of the same tools, run alternately
(base, new, base, new, ...) so drift in machine load hits both.

### `chess_perft 6` (start position, 119,060,324 nodes)

| run | base | new |
|---|---|---|
| 1 | 7.30 s (16.3 M nps) | 7.31 s (16.3 M nps) |
| 2 | 7.46 s (16.0 M nps) | 7.48 s (15.9 M nps) |
| 3 | 7.05 s (16.9 M nps) | 7.49 s (15.9 M nps) |

### `chess_perft 5` Kiwipete (193,690,690 nodes)

| run | base | new |
|---|---|---|
| 1 | 10.43 s (18.6 M nps) | 11.03 s (17.6 M nps) |
| 2 | 11.07 s (17.5 M nps) | 10.78 s (18.0 M nps) |

### `chess_bench` (medians of 3 repetitions, two alternating rounds)

| benchmark | base | new |
|---|---|---|
| `BM_PerftAfter/4` | 11.3 ms, 12.6 ms | 11.1 ms, 11.8 ms |
| `BM_PerftBefore/4` | 13.9 ms, 13.4 ms | 12.0 ms, 13.2 ms |
| `BM_GenerateMoveList` | 2531 ns, 2598 ns | 2640 ns, 2722 ns |
| `BM_GenerateCapturesOnly` | 531 ns, 568 ns | 627 ns, 560 ns |

**Result:** perft speed is the same within run-to-run noise (the spread
between two base runs, 7.05-7.46 s, is larger than the base/new
difference). Node counts are identical. Move generation alone may be ~3%
slower; the likely cause is `MoveList` growing from 256 to 512 entries
(crazyhouse positions reach 301 legal moves), which touches more stack, not
the variant branches. `chesscpp_engine bench` still searches exactly
1,138,925 nodes, so the search is unchanged too.

Why it stays cheap: every variant rule is behind one
`if (variant_ != Variant::Standard) [[unlikely]]` per function, the variant
state (pockets, check counters, 960 rook squares) is only read inside those
branches, and the variant code is in its own file, out of the hot functions'
instruction stream.

## 2. Variant perft results

All pass on Windows and Linux. Each case cites its source in
`tests/variant_tests.cpp`.

| variant | case | depth | nodes | source | time (Win) |
|---|---|---|---|---|---|
| Chess960 | start518 | 4 | 197,281 | python-chess `examples/perft/chess960.perft` | 13 ms |
| Chess960 | id0 | 3 | 12,189 | python-chess chess960.perft | <1 ms |
| Chess960 | id1 | 3 | 18,002 | python-chess chess960.perft | 1 ms |
| Chess960 | id2 | 3 | 10,471 | python-chess chess960.perft | <1 ms |
| Chess960 | id3 | 3 | 13,440 | python-chess chess960.perft | 1 ms |
| Chess960 | id4 | 3 | 31,058 | python-chess chess960.perft | 2 ms |
| Chess960 | id5 | 4 | 824,055 | python-chess chess960.perft | 53 ms |
| Chess960 | id6 | 4 | 732,757 | python-chess chess960.perft | 53 ms |
| Chess960 | id7 | 4 | 465,806 | python-chess chess960.perft | 30 ms |
| Three-check | kiwipete | 3 | 97,848 | python-chess `3check.perft` | 10 ms |
| Three-check | castling | 3 | 13,410 | python-chess 3check.perft | 1 ms |
| Three-check | checks remaining `1+3` | 3 | 12,407 | Fairy-Stockfish `tests/perft.sh` | 1 ms |
| Three-check | checks given `+2+0` | 3 | 12,407 | Fairy-Stockfish tests/perft.sh | 1 ms |
| Atomic | start | 4 | 197,326 | python-chess `atomic.perft` | 18 ms |
| Atomic | programfox1 | 3 | 45,237 | python-chess atomic.perft | 4 ms |
| Atomic | programfox2 | 3 | 23,353 | python-chess atomic.perft | 2 ms |
| Atomic | fairy | 2 | 148 | Fairy-Stockfish tests/perft.sh | <1 ms |
| Crazyhouse | start | 4 | 197,281 | python-chess `crazyhouse.perft` | 14 ms |
| Crazyhouse | all drop types | 2 | 75,353 | python-chess crazyhouse.perft | 1 ms |
| Crazyhouse | drops `[Qn]` | 3 | 88,634 | python-chess crazyhouse.perft | 5 ms |
| Crazyhouse | drops, 9th-rank pocket | 3 | 88,634 | python-chess crazyhouse.perft | 5 ms |
| Crazyhouse | middlegame | 3 | 58,057 | python-chess crazyhouse.perft | 4 ms |
| Crazyhouse | promoted (`Q~`) | 4 | 132,758 | python-chess crazyhouse.perft | 11 ms |
| Crazyhouse | midgame | 2 | 3,932 | Fairy-Stockfish tests/perft.sh | <1 ms |
| King of the Hill | start | 4 | 197,281 | Fairy-Stockfish tests/perft.sh | 15 ms |
| King of the Hill | fairy | 3 | 19,003 | Fairy-Stockfish tests/perft.sh | 2 ms |

The three start-position counts equal standard chess (197,281) for
Chess960 518, crazyhouse and KOTH: nothing variant-specific can happen in
four plies there. Atomic's 197,326 differs: a capture removes the capturer and
its neighbours, so the positions after the first exchanges are different
ones.

## 3. A bug perft found: the move list was too small

The first crazyhouse perft run crashed: the move generator wrote past the
end of the 256-entry `MoveList`. With several piece types in the pocket and
many empty squares, a crazyhouse position can have 301 legal moves (every
drop on every empty square, plus the board moves). Standard chess never gets
above 218, which is why 256 was safe until now. The fix was a 512-entry
list; the frame cost (about 4 KB per ply, ~512 KB for a 128-ply search) is
fine for the search stack. A depth-2 count against the published number
showed the problem at once; a unit test of "drops work" would not have.

## 4. Scenarios the check rejected

`ScenarioCheck.EveryEngineScenarioIsAchievableAgainstItsOpponent` plays each
engine scenario: the scenario's `solution` moves first, then full-strength
Stockfish for the learner against the scenario's opponent (Stockfish, 60 ms
per move; variants use our own engine on both sides). It found two real
problems before the scenarios shipped:

- **Repetition never ended a "hold the draw" scenario.** The goal tracker
  computed the result from the position alone, which can't see threefold
  repetition. It now receives `Game::result()`.
- **The bishop traps failed.** A goal-unaware Stockfish preferred a quiet
  winning move over trapping the bishop, and once it did capture, the
  original bare-king position was a dead draw. The fix: the scenarios carry
  the key moves (`"solution": ["b2b3", "c1b2"]`) and have pawns left after
  the capture.

A related design point: in "stop the pawn", a promotion only fails the goal
if the new queen survives the reply, so capturing it at once still counts
as stopping the pawn.

Final run (Windows; Linux gives the same verdicts):

| scenario | learner | moves played | verdict |
|---|---|---|---|
| pawn-square | Stockfish | e1d2 d2c2 c2b2 b2a3 a3a4 | no pawns left |
| pawn-opposition | Stockfish | e1e2 e2e1 e1e2 ... | drawn |
| pawn-rook-checks | Stockfish | h1h2 h2b2 | no pawns left |
| pawn-bishop-diagonal | Stockfish | f1d3 ... f5b1 | drawn |
| trap-bishop-a2 | Stockfish | b2b3 c2b3 | piece won |
| trap-knight-a1 | Stockfish | c1b2 | trapped |
| trap-bishop-h5 | Stockfish | g2g4 | trapped |
| trap-knight-h5 | Stockfish | g2g4 | trapped |
| trap-bishop-a7 | Stockfish | b7b6 c7b6 | piece won |
| trap-knight-h4 | Stockfish | g7g5 | trapped |
| mate-queen | Stockfish | 8 moves | mate |
| mate-rook | Stockfish | 15 moves | mate |
| mate-bishops | Stockfish | 15 moves | mate |
| hold-philidor | Stockfish | 19 moves | drawn |
| hold-philidor-2 | Stockfish | 16 moves | drawn (repetition) |
| hold-opposition | Stockfish | 6 moves | drawn |
| convert-lucena | Stockfish | c1d1 d1d4 ... b7b8q | b8 reached |
| koth-race | own engine | d2e3 b2a4 e3d4 | won (king on the hill) |
| threecheck-third | own engine | c4f7 | won (third check) |
| atomic-explosion | own engine | g5f7 | won (king exploded) |
| crazyhouse-drop-mate | own engine | R@a8 | mate |

The seven opening-trap scenarios are line goals with no engine: the loader
checks that every move of each line is legal, and the controller tests play
them through.

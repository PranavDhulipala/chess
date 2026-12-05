# Track 9 labs: your own engine

A worked version of the track-9 lab write-ups. Redo the measurements on your
own machine; numbers below are from the reference PC (Windows 11, MSVC 19.34,
Release, 16 logical cores) unless marked Linux (WSL Ubuntu 24.04, GCC 14).
Several other builds were running on the machine at the same time, so
absolute speeds are a little low; match results compare two players under
the same load, so they are fair.

## Speed: `chesscpp_engine bench`

`bench` searches 6 positions to depth 8 with one thread and a fresh 16 MB
table.

| platform | nodes | nps |
|---|---|---|
| Windows, MSVC Release | 1,138,925 | 0.83-0.91 M |
| Linux, GCC 14 Release | 1,138,925 | 0.88 M |

The node count is identical across runs and across compilers: the
single-threaded search is deterministic, so the node count is the search's
signature. A change that is only meant to be faster must not change it.

## 1. Every feature must earn its place

### Nodes to a fixed depth

`Search.EveryFeatureSavesNodes` counts nodes to depth 7 over three
positions with one feature switched off:

| configuration | nodes to depth 7 | vs all on |
|---|---|---|
| all features | 141,574 | 1.0x |
| no TT cutoffs | 997,318 | 7.0x |
| no null move | 244,255 | 1.7x |
| no LMR | 794,365 | 5.6x |
| no move ordering (MVV-LVA, killers, history) | 1,391,573 | 9.8x |

`bench 10` (6 positions, depth 10): NMP on 4,538,075 nodes in 7.2 s; NMP off
12.6 s. LMR off: 37.9 M nodes, 69 s (with the earlier R = 3 null move).

### Matches (SPRT, elo0 = 0, elo1 = 10, alpha = beta = 0.05)

`chess_match --a own --b own,<feature>=0 --movetime 40 --concurrency 8 --sprt 0 10`,
32 openings from `data/match_openings.txt`, each played with both colours.

| A vs B | games | W / D / L | Elo (95%) | LLR at stop | decision |
|---|---|---|---|---|---|
| own vs own,tt=0 | 146 | 83 / 40 / 23 | +151.7 +/- 51.2 | 2.99 | **H1** |
| own vs own,lmr=0 | 529 | 244 / 125 / 160 | +55.6 +/- 26.2 | 2.98 | **H1** |
| own vs own,nmp=0 | 1000 (cap) | 365 / 286 / 349 | +5.6 +/- 18.2 | 0.07 | none |

The SPRT needed 146 games for the big gain (TT) and 529 for the medium one
(LMR). For null-move pruning it would need thousands more: the gain, if any,
is smaller than the error bar after 1000 games.

**Is fewer nodes always more Elo?** No. The null move cut the nodes to depth
7 by 40%, but bought no measurable Elo at 40 ms per move. With the first
reduction tried (R = 3 + depth/6), a fixed-depth match (depth 7, `skill=12`)
was -88.7 +/- 42.7 Elo *for* the null-move side: it saved nodes by pruning
lines it should have searched. The milder R = 2 + depth/6 brought that to
-16.3 +/- 45.4 (128 games), which is what a reduction *should* cost at a
fixed depth: it searches less to the same nominal depth and wins back only
through the extra depth that the saved time buys. Node counts measure cost;
only games measure whether what was pruned mattered. Strong engines tune NMP
together with a good evaluation (verification search, `eval >= beta`
conditions, larger R as depth grows); with PeSTO alone our gain is small.

## 2. Race tolerance

With `key` instead of `key ^ data` in the check word (and `check == key` in
`probe` and `store`), `TT.ConcurrentWritersNeverProduceATornEntry` failed in
20 of 20 repeats (`--gtest_repeat=20`), each time with a few hundred bad
entries.

The interleaving: thread 1 stores position P1 into a slot (data D1, check
K1); thread 2 stores P2 into the same slot (data D2, check K2). The two
stores of each thread are separate, so the slot can end up with D2 and K1
(thread 2 wrote data, then thread 1 wrote check). A probe for P1 sees
`check == K1` and returns D2: another position's move and score.

With the XOR, the slot holds K1 ^ D1 only together with D1. Any mixture (D2
with K1 ^ D1) gives `check ^ data = K1 ^ D1 ^ D2`, which equals a probed key
only by a 1-in-2^64 accident, so the entry reads as empty. A torn entry costs
a miss, never a wrong answer.

Relaxed atomics are enough because nothing is published *through* the slot:
we never need "if I see the check word I also see the data". The XOR
validates the pair after the fact. They are still needed: racing plain
`uint64_t` reads and writes are a data race, which is undefined behaviour in
the C++ memory model (the compiler may assume no other thread writes, keep a
value in a register, or split the access), even though an aligned 64-bit
store does not tear on x86-64. Relaxed atomics compile to the same plain
`mov` instructions on x86, so they cost nothing.

## 3. Lazy SMP scaling

Time to depth 12 (`setoption name Threads value N`, Hash 64 MB, `go depth 12`;
seconds = nodes / nps from the depth-12 info line). Positions: start, Italian
(`r1bqkb1r/pppp1ppp/2n2n2/4p3/2B1P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 4 4`) and
Kiwipete.

| threads | start | Italian | Kiwipete | total | speed-up | nps (Kiwipete) |
|---|---|---|---|---|---|---|
| 1 | 3.02 s | 7.44 s | 10.57 s | 21.0 s | 1.0x | 0.56 M |
| 2 | 2.13 s | 6.14 s | 12.10 s | 20.4 s | 1.03x | 0.97 M |
| 4 | 1.92 s | 3.35 s | 6.80 s | 12.1 s | 1.74x | 1.64 M |
| 8 | 1.33 s | 2.88 s | 6.30 s | 10.5 s | 2.0x | 2.52 M |

4 threads vs 1 thread, 100 ms per move, 200 games: W 103 / D 72 / L 25,
**+143.1 +/- 39.9 Elo**.

nps grows almost linearly (4.5x at 8 threads); time to depth grows much
more slowly (2x), because the helpers search mostly the same tree and help
only through the table (cutoffs and better move ordering) and through
occasionally finishing a deeper iteration first. Time to depth also
underrates Lazy SMP: helpers widen the search at the same depth, so the
result of a depth-12 search with 8 threads is better than one with 1
thread. That is why engines measure SMP by games, not by time to depth.

## 4. Calibration against Stockfish

`chess_match --a own --b uci=<stockfish>,skill=N --movetime 100 --games 100 --concurrency 8`
(Stockfish 19, one thread):

| Stockfish Skill Level | W / D / L | our Elo difference (95%) |
|---|---|---|
| 3 | 61 / 9 / 30 | +111.4 +/- 69.1 |
| 8 | 7 / 17 / 76 | -294.6 +/- 80.7 |
| 12 | 2 / 12 / 86 | -424.3 +/- 105.9 |

So the engine sits between Skill Level 3 and 8, nearer 3. This is only a
rough anchor: Skill Level is not a rating (Stockfish weakens itself by
picking random sub-optimal moves from a MultiPV search, so it blunders in a
way no human or normal engine does, and the strength per level depends on
the time control and the hardware); 100 games give a +/- 70-100 Elo error
bar; and Elo is only transitive within a pool of similar players. For a real
rating, play a gauntlet against several rated engines (e.g. CCRL-listed
ones) at their test conditions.

## 5. Mate-score bug

With `score_to_tt` / `score_from_tt` returning the score unchanged, only
`TT.MateScoresAreStoredRelativeToTheNode` fails. The search tests still pass,
and `go depth 10` in the mate-in-3 position
(`r1b1kb1r/pppp1ppp/5q2/4n3/3KP3/2N3PN/PPP4P/R1BQ1B1R b kq - 0 1`) still
prints `score mate 3` and stops at depth 5: iterative deepening stops at the
first proven mate, before the table has been reused across iterations or
transpositions much.

The bug is real nevertheless. A mate score means "mate in N plies *from the
root*". Stored unadjusted at ply p and read back at ply q (a transposition,
or the next move of the game with a table that survives), the distance is
off by q - p plies. The engine then reports wrong mate distances ("mate 5"
for a mate in 3, or a mate one move shorter than possible), and worse, may
prefer a move that reaches a "shorter" stale mate over one that actually
mates sooner, and can shuffle without ever delivering mate in long endings.
That is why the unit test checks the conversion directly: a search test
would need a position where the bug changes the move.

## 6. NNUE against PeSTO (integration)

The app's own engine can evaluate with the track 10 network
(`data/nnue/chesscpp-768.nnue`) instead of PeSTO. Before making that the
default, it has to win a match. It does not:

| Match | Games | W / D / L (NNUE) | Result |
|---|---|---|---|
| SPRT, elo0 = 0, elo1 = 10, 40 ms/move, concurrency 6 | 21 | 1 / 0 / 20 | LLR -3.06, H0 accepted |
| Fixed, 100 ms/move, concurrency 4 | 200 | 5 / 7 / 188 | -541 +/- 120 Elo |

Speed on the same machine: about 600k nodes/s with NNUE, 930k with PeSTO.
(The SPRT ran on a busy machine; the fixed match is the one to quote.)

It is not an evaluator bug: at depth 1 the network's scores are close to
PeSTO's in ordinary positions, and the incremental and full refreshes
agree (`nnue_tests`). The network is the problem. It was trained on
positions from random games, labelled by material + piece-square tables
(25 cp mean error). So it only imitates PeSTO, worse, and positions from
real games are outside what it saw: the principal variations show early
king walks that PeSTO never plays. On top of that it is slower, so it
searches less deeply.

What would fix it: train on positions from engine self-play, labelled by
a deeper search (or game results), with far more data; then rerun this
SPRT. Until then, the stand-in coach and analyst use PeSTO (see
`ownStandIn()` in `src/ui/main.cpp`). The opponent uses PeSTO by default too;
turn on **Engine > ChessCpp engine: NNUE evaluation** to play the network,
and make it the default again once a retrained network wins this SPRT.

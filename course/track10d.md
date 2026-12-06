# Track 10D · Self-play retraining of the NNUE

**You will build** the loop that turns the track 10 network from a PeSTO
imitation into something our engine learned from its own games:

- **`chess_selfplay`** (C++): many concurrent self-play games of our engine at
  a fixed number of nodes per move, from random opening plies, with
  adjudication. Each quiet position becomes a 36-byte record: the board, the
  search score and the game result. Duplicates are dropped.
- **`python/nnue_selfplay_train.py`** (PyTorch, GPU when present): the same
  768→2×256→32→1 network, trained on a blend of score and result, with a
  quantization-aware forward pass, exported to the existing `.nnue` format.
  The export is checked bit-exact against the C++ evaluator.
- **`tools/nnue-selfplay-loop.sh`**: generate → train → SPRT against the
  champion → promote only on H1. Every generation goes into
  `data/nnue/generations.tsv` with its data, seed and match result.

**You will learn**:

- **Data beats architecture**: where training positions come from, what
  labels mean, and how they interact with the search that uses the network.
- **Throughput engineering** in C++: one search per thread, a lock held only
  to append a finished game, positions per second per core.
- **Quantization-aware training**: rounding in the forward pass with
  straight-through gradients, so the integer network computes what was trained.
- **Statistics**: why a network is promoted only on an SPRT, never on a
  validation loss.

```text
python tools/make_exercise.py --track 10 --out ../track10   # 10D's blocks are labelled track10
```

## Background

Track 10's network was trained on positions from *random* games, labelled by
material and piece-square tables. It lost about 540 Elo to PeSTO
(`docs/labs/track09.md`, section 6): it never saw positions from real games,
and its labels were a worse PeSTO. 10D keeps the network and changes the data.

**Labels.** A position from a self-play game carries two signals. The search
score (side to move, centipawns) is precise but biased by what the search
can see. The game result is unbiased but noisy: one blunder 40 moves later
decides it. The trainer blends them:

```text
target = lam * sigmoid(score / 400) + (1 - lam) * result / 2      (lam = 0.7)
loss   = (sigmoid(y) - target)^2
```

**Quiet positions only.** The network sees the board, not the capture about
to happen. A position in check, or whose best move is a capture or a
promotion, is not recorded; neither are mate scores or |score| > 3000.

**Quantization-aware training.** The C++ network is integers: activations
`0..127`, weights `round(w * 64)`. Training in float and rounding at the end
loses accuracy the training never saw. The forward pass rounds instead
(`fake_quant`) and passes the gradient straight through.

## Steps

1. **The record format** (`src/selfplay/selfplay.hpp`). 36 bytes: 32 bytes
   of nibbles (two squares per byte), side to move, result, int16 score.
   `encode` and `decode`; `SelfplayRecord.*` must pass.
2. **One game** (`play_game`, the `track10` block in `selfplay.cpp`). Random
   opening plies, then a fixed-node search per move. End the game on mate,
   stalemate, the 50-move rule, threefold repetition, insufficient material,
   or adjudication. Fill in every record's result at the end, from its own
   side to move. `Selfplay.GameRecordsQuietPositionsWithConsistentResults`.
3. **Many games** (`run`): `std::jthread`s pulling game numbers from an
   atomic counter, each with its own evaluator clone and a seed derived from
   the game number (so a run is reproducible whatever the thread count).
   Deduplicate on board + side to move. `Selfplay.RunDropsDuplicatesAcrossGames`.
4. **Features on the GPU** (`features` in the trainer): unpack the nibbles
   and build both perspectives' one-hot inputs, exactly as
   `src/nnue/features.hpp` does. `test_features_match_the_cpp_feature_indices`.
5. **The quantization-aware forward pass** (`Net.forward`).
   `test_train_and_export_agree_with_cpp`: float and integer agree to a few cp.
6. **Run a generation**: `tools/nnue-selfplay-loop.sh 1`.

## Definition of done

- `selfplay_tests` passes; `pytest python/tests` passes in a venv with
  PyTorch (the 10D tests skip without it).
- A retrained network wins the SPRT [0, 10] against PeSTO, becomes
  `data/nnue/chesscpp-768.nnue`, and `EvalChoice::use_nnue` defaults to true
  again (`src/search/nnue_evaluator.hpp`).
- Every generation, promoted or not, is in `data/nnue/generations.tsv`.

## Labs

1. **Throughput.** Positions per second per core for 1, 2, 4, 8 and 14
   threads. Where does it stop scaling, and why (memory bandwidth, the
   lock, hyper-threads)?
2. **Elo per generation**, against PeSTO and against the previous
   generation. How many positions did each gain cost?
3. **What the label depth buys.** The same number of games at 1,000, 5,000
   and 20,000 nodes per move.
4. **Score against result.** Train with `--lam 1.0`, `0.7` and `0.3` on
   the same data; match them.

Write them up in `docs/labs/track10d.md`.

## Interview questions this track answers

- Why train an evaluator on positions from the engine's own games rather
  than random ones?
- What is the trade-off between search-score labels and game-result labels?
- What does quantization-aware training do, and what is a straight-through
  estimator?
- Why gate a new network with an SPRT match instead of a lower validation loss?
- How do you make a multi-threaded data generator reproducible?

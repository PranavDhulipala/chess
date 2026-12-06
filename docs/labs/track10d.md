# Track 10D lab: self-play retraining

Machine: Ubuntu 24.04, 16 hardware threads at up to 5 GHz, RTX 3070 Laptop
(driver 535, PyTorch 2.5.1 + CUDA 12.1). The full ledger is
`data/nnue/generations.tsv`.

## Throughput

`chess_selfplay --nodes 5000 --threads 14`, PeSTO: about **1,000-1,150
positions/s** (70-80 per thread), 79 recorded positions per game after the
filters, 4% duplicates. The search dominates: at 5,000 nodes a move costs
about 4 ms on one thread. Generating data is the bottleneck by far; training
on 1.6M positions takes 2 s per epoch on the GPU.

## Generations

| Gen | Data | Against PeSTO (SPRT [0, 10], 40 ms/move) | Against the 10C network (100 games) |
|---|---|---|---|
| 1 | 20,000 games, 1.58M positions, 5,000 nodes | W 0 D 3 L 15, H0 | +139 ± 70 Elo |

Generation 1 fixes much of what the data was missing: it beats the
random-position network by about 140 Elo. It is still far from PeSTO.

Why, as far as measured:

- **Speed.** From the same position, PeSTO searches about 1.45M nodes/s
  and reaches depth 11 in 0.5 s; the network searches about 0.94M nodes/s
  and reaches depth 9. Two plies is a lot of Elo, before any difference in
  evaluation.
- **Fit.** Validation loss was still falling at 40 epochs (0.0070). The
  mean distance between the search score and the network is ~150 cp on
  held-out positions, which includes the result part of the blend.
- **Data.** 1.6M positions is small for 200k weights; generation 2 plays
  100,000 games.

## CUDA batch evaluation (track 10, first run on a GPU)

`nnue_bench --benchmark_filter='Batch|Cuda'`, measured while the self-play
generator used 14 threads (the CPU numbers are low for that reason):

| Batch | CPU batch (positions/s) | CUDA end to end, 1 stream | 4 streams |
|---|---|---|---|
| 1 | 17k | 42k | 42k |
| 64 | 106k | 2.0M | 2.0M |
| 512 | 127k | 4.3M | 4.3M |
| 4096 | 111k | 5.0M | 6.0M |

Repeat the CPU column on an idle machine before quoting the crossover.

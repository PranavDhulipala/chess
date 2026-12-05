# Track 12 lab: load test and saturation (production operations)

Reference numbers for lab 2 of `course/track12.md` part 2. Re-run on your
own machine: the absolute numbers will differ, but the shape should not.

## Setup

- **Machine:** Ubuntu 24.04 on WSL2, Intel i7-10870H (8 cores, 16 threads,
  2.2 GHz base). Release build (`linux-gcc`, GCC 14), commit `8d22a7a` plus
  the `chess_load` fix. Built-in metrics backend. SQLite on the WSL ext4
  filesystem.
- **Server:** one I/O thread, pinned to CPU 0:

  ```sh
  taskset -c 0 chess_server --port 7979 --db /tmp/t12_load/load.db --threads 1 \
      --pbkdf2-iterations 1000 --rate-per-second 1000000 --log-level warn
  ```

  - `--pbkdf2-iterations 1000` keeps login cheap. Login is not what we
    measure.
  - `--rate-per-second 1000000` turns off the per-connection rate limit
    (default 50 requests/s). With the default, a single `chess_load` game
    with no think time exceeds 50 requests/s on its first move burst. The
    run then measures the rate limiter, not the server. Our first sweep
    did exactly that (see "Mistakes" below).
- **Load:** `chess_load` on CPUs 1–15, for N = 1, 2, 4, …, 256 games at
  once:

  ```sh
  taskset -c 1-15 chess_load --port 7979 --games N --duration 10 --moves 40 --ramp-ms 1000 --json
  ```

  - Each game uses two connections. Moves are random and legal. The
    players do not think between moves (`--think-ms 0`), and they resign
    after 40 plies.
  - So every game is a closed loop: the next move is sent as soon as the
    previous one is pushed to the opponent.

## Results

| N games | moves/s | games/s | move p50 | move p90 | move p99 | max | errors |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 3,332 | 83 | 0.21 ms | 0.26 ms | 0.37 ms | 9.7 ms | 0 |
| 2 | 5,504 | 138 | 0.23 ms | 0.30 ms | 0.66 ms | 28.6 ms | 0 |
| 4 | 5,703 | 143 | 0.43 ms | 0.55 ms | 1.07 ms | 36.1 ms | 0 |
| 8 | 5,431 | 137 | 0.84 ms | 1.21 ms | 1.98 ms | 40.6 ms | 0 |
| 16 | 5,641 | 142 | 1.71 ms | 2.25 ms | 4.15 ms | 39.9 ms | 0 |
| 32 | 5,416 | 137 | 3.63 ms | 4.51 ms | 22.3 ms | 51.6 ms | 0 |
| 64 | 4,994 | 128 | 7.35 ms | 9.38 ms | 29.1 ms | 79.6 ms | 0 |
| 128 | 4,626 | 122 | 14.9 ms | 20.7 ms | 87.8 ms | 115.9 ms | 0 |
| 256 | 4,131 | 115 | 31.4 ms | 51.5 ms | 141.7 ms | 222.5 ms | 0 |

Two notes on the columns:

- The move latency is measured by the client, from request sent to
  `MoveOk`.
- The push latency (to the opponent's `MovePlayed`) was within 2 µs of
  it everywhere, so it is not shown.

Server side, after the whole sweep:

- `chess_moves_total` was 450,690 and `chess_games_finished_total`
  11,535.
- The mean handler time (`chess_move_latency_seconds` sum/count) was
  **19 µs**.
- The RSS was 264 MB at the end, after about 1,000 users and 11,500
  games. We did not profile it: find out where it goes before you trust
  a memory budget.
- SIGTERM drained cleanly.

## Analysis

**Saturation at N ≈ 2.** One game alone gets 3,300 moves/s. Each move
is a round trip through the loopback stack and two context switches, and
the server waits idle between them. With two games the server core is
already busy, at about 5,500 moves/s. After that, adding games adds no
throughput. It adds only queueing: p50 doubles each time N doubles, as
Little's law predicts.

With throughput X fixed, the time each request spends in the system is
W = N / X. Each game has exactly one request outstanding, so W ≈ N / X:

| N | N / X | Measured p50 |
|---:|---:|---:|
| 32 | 32 / 5,416 s = 5.9 ms | 3.6 ms |
| 256 | 256 / 4,131 s = 62 ms | 31 ms |

The measured value is lower because each move is two half-trips of the
loop (the mover's `MoveOk`, then the opponent's turn).

**Throughput falls past saturation.** It drops from 5,700 to 4,100
moves/s, about 28%, between N = 4 and N = 256. More connections mean
more per-connection overhead per move: wake-ups, smaller batches, cache
misses over more session state. A server should shed load (rate limits,
admission control) before this point, not after.

**The 50 ms p99 SLO holds up to N = 64** (p99 29 ms) and breaks at
N = 128 (88 ms). The p99 jumps (22 ms at N = 32) are the database. When
a game ends, `add_game` commits on the I/O thread. SQLite commits are usually
under 1 ms (the drill baseline averaged 0.6 ms), but the server log shows
`add_game` commits of 100–200 ms on WSL's ext4 (`db slow` warnings). Every game queued behind that commit waits for
it. This is the same mechanism as the slow-DB drill
(`docs/ops/postmortems/2026-12-05-slow-db-drill.md`).

## Games per core

These players never think. Real players take about 10 s per move, which
is 0.1 moves/s per game for both sides together. Capacity planning:

- **Raw capacity:** 5,000 moves/s ÷ 0.1 moves/s per game ≈ 50,000
  concurrent games per core, if moves were the only cost.
- **Latency budget:** the SLO holds at 64 *always-moving* games. That is
  about 5,000 moves/s at p99 29 ms. Real games send their moves at
  random times, so the comparable bound is the request rate, not N.
  Planning for **≤ 60% of saturation** (≈ 3,300 moves/s per core) keeps
  the p99 far below 50 ms. That rate is about **30,000 concurrent human
  games per core**.
- **The real limits are elsewhere:**
  - two connections per game (60,000 sockets: file descriptors, kernel
    memory);
  - the session memory per user (measured above);
  - database commits. At 30,000 games and 40-move games of ~7 minutes,
    about 70 games end per second. That is 70 SQLite commits/s on the
    I/O thread. On average that is cheap (about 4% of the core at
    0.6 ms each). But every 100–200 ms commit stalls all 30,000 games, so
    commits are the first thing that breaks the p99.

  So, in practice: move game storage off the I/O thread (follow-up 4 of
  the postmortem) before scaling up. Until then, plan on 5,000–10,000
  games per core and watch `chess_db_latency_seconds`.

## Mistakes worth repeating

The first sweep, run with the default rate limit, reported 9 moves/s for
one game and 2,672 moves/s for 64. Throughput *grew* with N, which made
no sense. Two problems stacked:

1. **Rate limiting.** A game with no think time sends far more than 50
   requests/s per connection, so its first burst was rate limited.
   Slower games (larger N) stayed under the limit.
2. **A bug in `chess_load`.** After the failed move it skipped the
   resign, then waited 2 × 10 s for a `GameOver` that never came. Each
   run was mostly idle waiting.

The fix (resign after any failed request) is in `apps/chess_load.cpp`.

The lesson: when a load test's curve has the wrong shape, check the
errors column and the load generator before you believe the server
numbers. Every run with `errors > 0` is suspect.

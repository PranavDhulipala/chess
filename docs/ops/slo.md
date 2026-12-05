# chess_server service level objectives

Track 12. These objectives are what `deploy/prometheus/alerts.yml` records
and alerts on, what the Grafana dashboard shows, and what the load test in
`docs/labs/track12-ops.md` measures against.

## What users care about

A player cares about two things:

1. **The server works.** A request gets an answer, and the answer is not
   "internal error".
2. **Moves feel instant.** The opponent sees a move as soon as it is made.

Each of these becomes an SLI (a measured ratio), and each SLI gets an SLO (a
target for that ratio over a window).

## SLIs

| SLI | Definition | Source |
|---|---|---|
| Availability | 1 − (`Internal` error replies ÷ protocol requests) | `chess_errors_total{code="internal"}`, `chess_requests_total` |
| Move latency | share of moves the server handles in under 50 ms | `chess_move_latency_seconds_bucket{le="0.05"}` ÷ `_count` |
| Readiness | share of scrapes where `/api/ready` is 200 | `chess_ready`, Prometheus `up` |

Notes on the definitions:

- **Only server faults count against availability.** `IllegalMove`,
  `NotYourTurn` and `RateLimited` are the server working correctly. Counting
  them would let a buggy client burn our error budget.
- **Move latency is measured in the server**, from decoding the request to
  producing the reply. That includes the game service lock and, at the end
  of a game, the database write. It does not include the network.
  `chess_load` measures the network part from the client side (push latency).
- **50 ms is a bucket boundary** (`ops::latency_buckets()`), so the "good
  ratio" is an exact count. The p99 from `histogram_quantile` is interpolated
  inside a bucket and is only an estimate. Alert on the ratio; graph the
  quantile.

## SLOs

| SLO | Target | Window | Error budget |
|---|---|---|---|
| Availability | 99.9% | 28 days, rolling | 0.1% of requests (about 1,000 per million) |
| Move latency | 99% of moves < 50 ms | 28 days, rolling | 1% of moves may be slower |
| Move latency (p99) | p99 < 50 ms | 5 minutes | (paging threshold, see below) |

Why these numbers:

- **99.9%** allows about 40 minutes of total outage in 28 days. That is
  achievable for one process, a database, and a rollback script. 99.99%
  would need redundancy we do not have.
- **50 ms** is well below what a human notices between moves (about
  100 ms). The load test shows an idle server handles a move in well under
  1 ms (`docs/labs/track12-ops.md`), so 50 ms leaves room for the database,
  the lock and a busy host.

## Error budget policy

`chess:error_budget_remaining:ratio28d` runs from 1 (untouched) down to 0
(spent).

- **More than 50% left:** ship as usual.
- **25% to 50% left:** releases need a rollback plan that has been tested
  (`deploy/rollback.sh deploy` with its readiness gate).
- **Less than 25% left:** only reliability fixes ship until the budget
  recovers.
- **Spent:** a postmortem (`docs/ops/postmortems/`) and a freeze on feature
  work.

The burn rate is how fast the budget is being spent: the error ratio divided
by 0.001. At a burn rate of 1, the budget lasts exactly 28 days. At 14.4, it
is gone in 2 days. The alerts follow the multi-window, multi-burn-rate
pattern from the Google SRE workbook:

| Alert | Condition | Means | Action |
|---|---|---|---|
| `ChessAvailabilityBurnRateFast` | burn > 14.4 over 1 h **and** 5 m | 2% of the budget in an hour | page |
| `ChessAvailabilityBurnRateSlow` | burn > 6 over 6 h **and** 30 m | 5% of the budget in 6 hours | ticket |
| `ChessMoveLatencyHigh` | p99 > 50 ms for 10 m | the latency SLO is at risk | page |

The short window in each pair makes the alert stop soon after the problem
does. The long window keeps one bad minute from paging anyone.
`ops::burn_rate` and `ops::error_budget_used` (`src/ops/stats.hpp`) do the same
arithmetic in C++; `OpsStats.ErrorBudget` tests it.

## What is not an SLO (yet)

- **Game durability.** Every finished game, including games aborted by a
  shutdown, is stored with its outbox event. This is tested
  (`NetOps.DrainDeadlineAbortsAndStoresGamesAndFlushesTheOutbox`), but it is
  not measured in production.
- **Spectator latency** (WebSocket pushes). There are few spectators and it
  is best effort.
- **Analysis** (`--engine`). The engine is part of readiness, but the server
  plays games without it.

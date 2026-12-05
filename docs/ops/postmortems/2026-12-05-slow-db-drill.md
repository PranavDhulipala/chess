# Postmortem: slow-database drill, 2026-12-05

**Type:** planned drill (drill 1 in `docs/ops/drills.md`), not a real incident.
**Status:** complete. Follow-ups are open.
**Blameless:** this document is about the system and its signals, not about people.

## Summary

We turned on `fault.db_latency_ms = 250` for 20 seconds, with 8 games
under load. Every database call then took 250 ms longer.

- **Throughput fell 86%:** 384 to 55 moves/s.
- **Client p99 move latency rose 227×:** 1.04 ms to 236 ms.
- **Server-side signals hid it.** The server's own move-latency histogram
  recorded *one* slow move out of 960. The paging alert
  `ChessMoveLatencyHigh` would not have fired. `/api/ready` stayed 200
  even when its database check took 2.85 s.

The only server-side signals that showed the cause were
`chess_db_latency_seconds` and the `db slow` log lines. They feed a
ticket-level alert (`ChessDbSlow`), not a page.

The main finding: **our latency SLI measures the wrong interval.** It
times the move handler, but users wait mostly in the queue in front of
it.

## Setup

- Ubuntu 24.04 on WSL2, Intel i7-10870H (16 logical CPUs). Release build
  (`linux-gcc`), commit `8d22a7a`, builtin metrics backend.
- Server command:
  `chess_server --port 7980 --db /tmp/t12_drill/drill.db --flags-file flags.json --flags-poll-ms 200 --pbkdf2-iterations 1000 --log-format json`.
  It ran with 1 I/O thread and the default rate limit of 50 requests/s
  per connection.
- Load: `chess_load --games 8 --duration 15 --think-ms 20`, run three
  times: baseline, fault on, recovered.
- Snapshots: `/metrics` and `/api/ready` before and after each phase,
  plus one taken 7 s into the fault.
- No Docker, Prometheus or Grafana: the values below come from the raw
  `/metrics` text.

## Timeline (UTC)

| Time | Event |
|---|---|
| 20:00:06 | Server starts. `/api/ready` returns 200. |
| 20:00:07 | Baseline load begins (15 s). |
| 20:00:22.6 | Flags file set to `{"fault.db_latency_ms": 250}`. The server logs `flags reloaded` within one 200 ms poll. |
| 20:00:23.7 | First `db slow` warning (`op=pending_events`, 250 ms): the outbox poller, not a move. |
| 20:00:24.7 | `db slow` on `op=stats`: the readiness check. |
| ~20:00:30 | Snapshot during the fault. `/api/ready` returns **200**, with `db.latency_ms = 2852`. |
| 20:00:41 | Load phase ends: 17.5 s instead of 15, because the last games waited on the database. |
| 20:00:43.1 | Flags file reset to `{"fault.db_latency_ms": 0}`. `flags reloaded`. |
| 20:00:44 | Recovery load phase: back to baseline right away. |
| 20:00:59 | SIGTERM. The drain finishes with 0 live games and flushes 8 outbox events. |

## What the signals showed

| Signal | Baseline | Fault (250 ms) | Recovered |
|---|---|---|---|
| `chess_load` moves/s | 384 | **55** | 380 |
| `chess_load` games/s | 10.1 | 1.37 | 9.6 |
| `chess_load` move p50 / p99 (client) | 0.42 / 1.04 ms | 0.45 / **236 ms** | 0.56 / 1.12 ms |
| `chess_move_latency_seconds`, moves > 100 ms | 0 of 5769 | **1 of 960** | 0 of 5704 |
| `chess_move_latency_seconds` mean | 23 µs | 265 µs (the one outlier, 0.1–0.25 s, is most of it) | 24 µs |
| `chess_db_latency_seconds{op="add_game"}` mean | 0.6 ms | 252 ms | 0.7 ms |
| DB time in the fault window (all ops) | | ≈ 15 s of 20.5 s | |
| `chess_faults_injected_total{fault="db_latency"}` | 0 | 61 | 61 (stopped) |
| `db slow` log lines | 0 | 61, each with a trace id | 0 |
| `/api/ready` | 200 | **200** (`db.latency_ms` 2852) | 200 |
| errors | 0 | 0 | 0 |

The DB-time figure is 61 injected delays × 250 ms ≈ 15.3 s. It matches
the growth of the `chess_db_latency_seconds_sum` series over the window
the flag was on (22.6 s to 43.1 s). Every one of those calls held the
service mutex, and most ran on the single I/O thread. For about 75% of
the window, the server could not serve anyone.

## Root cause

Two design choices combine.

1. **Database calls run on the I/O thread, under the service mutex.**
   Three paths call the database:
   - a game ends (`GameService::finish` stores it in `add_game`; in
     `chess_load` most games end with a resign, not a move);
   - the outbox poller (`outbox_loop` runs `dispatch_outbox` on
     `impl.io`: one `pending_events`, then one `mark_dispatched` per
     event);
   - the readiness check (`check_database` takes the service mutex,
     then calls `stats()`).

   While any of these runs, the one I/O thread is blocked. Every other
   game's frames wait in the socket buffers. One slow dependency on a
   shared thread and lock delays all requests, not only the ones that
   use it.

2. **The latency SLI times the handler, not the request.**
   `chess_move_latency_seconds` starts in `handle_move`, after the frame
   has waited for the thread. During the fault the handler stayed fast
   (a median well under 1 ms; one move of 960 took over 100 ms): the moves were waiting *before* it. Clients
   measured 236 ms at p99 while the server measured under 1 ms.

The readiness check made it worse. It has no latency limit, so a database
answer after 2.85 s still counts as "ok".

## What went well

- **The cause was visible.** `chess_db_latency_seconds{op}` went from
  sub-millisecond to 250 ms for every operation. The `db slow` lines
  named the operation, and each carried a trace id to follow.
- **The flags file took effect within one poll** (200 ms), both on and
  off. Recovery was immediate, with no restart.
- **No errors, no lost games:** 0 client errors, and every finished game
  was stored. The drain flushed the 8 pending outbox events on shutdown.
- **`chess_faults_injected_total` stopped growing** when the flag was
  reset, which is how you confirm a drill is over.

## What went badly

- **The SLO metric missed an 86% throughput loss.** `ChessMoveLatencyHigh`
  (page) would not have fired. `ChessDbSlow` (ticket, `for: 5m`) would
  have fired only after 5 minutes.
- **Readiness reported "ok" for a database that took 2.85 s.**
- **The drill guide predicted the wrong thing.** It said moves that end a
  game would take 250 ms. In fact games mostly ended by resign, so the
  cost showed up in other games' queueing.
- **Load-generator bug, found while preparing the drill.** After a
  failed request, `chess_load` skipped the resign and then waited 2 ×
  10 s for a `GameOver` that never came. That turned one rate-limited
  request into 20 s of silence. Fixed in this branch: it now resigns
  after an error.

## Follow-ups

| # | Action | Type | Owner |
|---|---|---|---|
| 1 | Measure request latency from frame receipt (or add `chess_event_loop_lag_seconds`, e.g. a timer that measures its own lateness). Make that the SLI. | detection | track 12 learner (lab) |
| 2 | Add a probe-based SLI: a synthetic client that plays a move every 10 s and records end-to-end latency. | detection | ops |
| 3 | Give the readiness `db` check a latency budget (e.g. fail above 1 s) and measure it without the service mutex. | detection | server |
| 4 | Move database writes off the I/O thread and out of the service mutex. For example, hand `finish()`'s write to a worker and run the outbox poller on a separate executor. | mitigation | server |
| 5 | Lower `ChessDbSlow` to `for: 2m`. Consider paging when it fires together with a throughput drop. | alerting | ops |
| 6 | Update the drill 1 expectations in `docs/ops/drills.md`. | docs | done in this branch |

## Lessons

- **Measure what users wait for.** A handler timer is a useful
  diagnostic, but a poor SLI: queueing happens before it starts.
- **Under load, a slow dependency on a shared thread or lock becomes
  everyone's latency.** Throughput is what reveals it.
- **Run the drill before you need it.** Every signal here "worked" as
  designed, and the paging alert still would have stayed silent.

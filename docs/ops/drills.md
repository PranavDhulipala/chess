# Incident drills

Track 12. A drill breaks something on purpose, with a feature flag, while
you watch the server's signals. The point is to learn what an incident
looks like before a real one happens. Does the dashboard show it? Does an
alert fire? Does the runbook work? Is anything lost?

Every drill uses a `fault.*` flag (see `docs/ops/flags.md`). Each one is off
by default, counted in `chess_faults_injected_total{fault}`, and announced by
the `ChessFaultInjectionActive` alert.

## Before any drill

1. **Say so.** In the team channel: what, when, and who is watching.
2. **Have load.** A drill on an idle server shows nothing. In another
   terminal, run:

   ```sh
   chess_load --port 7878 --games 8 --duration 600 --think-ms 50
   ```

3. **Record the baseline.** Take a snapshot of `/metrics`, `/api/ready`,
   and the dashboard's p99 and moves/s.
4. **Know how to stop.** Every drill ends by restoring the flags file. Keep
   the command ready in a terminal.

### Without Docker

You only need the server, the load generator, and `curl`:

```sh
echo '{}' > /tmp/flags.json
chess_server --port 7878 --db /tmp/drill.db --flags-file /tmp/flags.json \
             --pbkdf2-iterations 1000 --flags-poll-ms 200 2> /tmp/server.log &
chess_load --port 7878 --games 8 --duration 60 --think-ms 20 &
watch -n1 'curl -s localhost:7878/metrics | grep -E "^chess_(move_latency_seconds_(count|sum)|db_latency_seconds_(sum|count)|faults|ready|games_active)"'
```

### With the stack

With `deploy/compose.yaml`, copy a prepared file over the mounted one, for
example `cp deploy/flags.db-slow.json deploy/flags.json`, and watch Grafana.

## Drill 1: slow database

**Flag:** `{"fault.db_latency_ms": 250}`

**Question:** what does a slow database do to move latency? Which signal
shows the cause, not only the symptom?

| Watch | Expect (measured: `docs/ops/postmortems/2026-12-05-slow-db-drill.md`) |
|---|---|
| `chess_db_latency_seconds{op}` | about 250 ms for **every** operation: `add_game`, the outbox (`pending_events`, `mark_dispatched`), the readiness check (`stats`) |
| `chess_load` output | moves/s falls by most of its value (384 to 55 in the reference run); client p99 jumps to about 250 ms |
| `chess_move_latency_seconds` | **barely moves.** It times the handler, and the moves wait *before* it |
| `/api/ready` | stays 200, but the `db` check's `latency_ms` grows to seconds |
| log | `"db slow"` warnings with `op` and `ms`, each carrying a trace id |

**What to learn:** the database is called on the server's I/O thread and
under the service mutex: when a game is stored, by the outbox poller, and
by the readiness check. While one call waits, every request in every game
waits too. One slow dependency on a lock that everyone shares is a classic
cause of tail latency.

The second lesson is about measurement. The server's own latency
histogram misses all of it, so the paging alert stays silent. Only the
client's view (`chess_load`, a synthetic probe) shows what players feel.
The postmortem has the numbers and the follow-ups.

**Stop:** `{"fault.db_latency_ms": 0}`. Latency recovers within one poll
interval.

## Drill 2: engine crash loop

**Precondition:** the server runs with `--engine` (Stockfish, for
example). Without an engine, this drill has nothing to break.

**Flag:** `{"fault.engine_crash_loop": true}`

**Question:** does readiness catch a dependency that crashes every time it
starts? Do the restarts back off, or spin?

| Watch | Expect |
|---|---|
| `chess_engine_up` | 0 |
| `chess_engine_restarts_total` | grows, more slowly over time: backoff from 200 ms, doubling to 10 s |
| `/api/ready` | 503, with `"engine": {"ok": false, "detail": "... restarts in the last 60 s"}` |
| alerts | `ChessServerNotReady`, then `ChessEngineCrashLoop` |
| games | **unaffected**: playing does not need the engine |

**What to learn:** readiness answers "should this instance get traffic?". If
the engine is part of readiness, an engine crash takes the server out of
the load balancer, even though games would still work.

Decide whether that is what you want. Making the check non-critical
(`HealthCheck::critical = false`) reports the engine without failing
readiness. Write the decision down.

**Stop:** `{"fault.engine_crash_loop": false}`. The monitor still reports a
crash loop until the restarts leave the 60 s window. That is intended: it
proves stability before reporting healthy again.

## Drill 3: dropped connections

**Flag:** `{"fault.drop_connection_pct": 5}`

**Question:** do clients survive a flaky network without losing or
duplicating a move?

| Watch | Expect |
|---|---|
| `chess_faults_injected_total{fault="drop_connection"}` | grows |
| `chess_connections_accepted_total` | grows at the same rate: every drop is a reconnect |
| `chess_load` output | `errors 0`, moves/s a bit lower, push latency p99 higher (reconnect backoff) |
| `chess_moves_total` vs. the moves `chess_load` reports | equal: no move played twice (idempotency keys) |

**What to learn:** this tests the track 8 resilience features (reconnect
with backoff, session resume, idempotent retries) under a steady rate of
failures, not just once in a unit test. Try 50%: what breaks first?

**Stop:** `{"fault.drop_connection_pct": 0}`.

## After every drill

- Restore the flags file and check that `chess_faults_injected_total` has
  stopped growing.
- Write down what you expected and what happened, using the template in
  `docs/ops/postmortems/`. A drill that shows nothing surprising is still
  worth one paragraph.
- File the follow-ups: missing alerts, a confusing dashboard panel, a
  runbook step that did not work.

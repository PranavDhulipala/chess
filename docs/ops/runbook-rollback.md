# Runbook: rolling back chess_server

> **UNVERIFIED: not run (no Docker available).** The commands below match
> `deploy/rollback.sh` and `deploy/compose.yaml`, which have only been
> exercised with `--dry-run`. Correct this page after the first real drill.

**Owner:** whoever is on call for `chess_server`.
**Tools:** `deploy/rollback.sh`, the Grafana dashboard "chess_server"
(http://localhost:3000), Prometheus alerts (http://localhost:9090/alerts),
container logs (`docker compose -f deploy/compose.yaml logs chess_server`).
**SLOs** ([slo.md](slo.md)): move latency p99 < 50 ms; availability 99.9%
(1 − internal errors / requests) with a 0.1% error budget over 28 days.

## 1. Decide: roll back or roll forward?

Roll back by default when the problem **started with a release** (the
"Deploys" annotation or the "Build version" panel lines up with the first bad
data point). A rollback is the fastest known-good state: one command, about a
minute, no new code under pressure.

| Situation | Do |
|---|---|
| Burn-rate alert (`ChessAvailabilityBurnRateFast/Slow`) or `ChessMoveLatencyHigh` within hours of a deploy | **Roll back**, then investigate |
| New version never got ready | Nothing: `rollback.sh deploy` already rolled back automatically (exit 1). Investigate the logs |
| The fix is a one-line config or feature-flag change (e.g. turn off `protocol.v2`, reset a `fault.*` flag) | **Flip the flag** in `deploy/flags.json`: faster than either, no restart |
| The release contains a **non-additive migration** that already ran (see section 4) | **Roll forward** with a fix; the old binary will refuse the schema |
| The previous version has a worse known bug (e.g. data loss, security fix) | **Roll forward** |
| Cause is outside the release (Postgres down, host out of disk, engine binary missing) | Neither: fix the dependency; a rollback will not help and burns time |
| Not sure | Roll back. It is cheap to redeploy afterwards |

## 2. Pre-checks (two minutes, not more)

1. **What is running, what is previous?**
   `deploy/rollback.sh status` prints current and previous versions, the last
   releases, the container state, `/api/ready` and `/api/version`.
   Confirm "previous" is the version that was healthy before the incident.
2. **Is the previous image still present?**
   `docker image inspect chesscpp/chess_server:<previous>`; if it was pruned,
   rebuild it from that release's tag with track 11's Dockerfile first.
3. **Schema compatibility.** Did the release being rolled back ship a migration?
   Check its release notes / `src/storage` migrations. Additive only (new
   tables, new nullable columns, new indexes) → safe. Anything else → read
   section 4 before going further.
4. **Is anything else in flight?** Only one `rollback.sh` runs at a time (it
   takes a lock); make sure nobody is mid-deploy or mid-drill. A running
   incident drill shows `ChessFaultInjectionActive`: reset `deploy/flags.json`
   first, it may be the whole problem.
5. **Announce** that you are rolling back (section 6), then act.

## 3. Steps

```sh
deploy/rollback.sh rollback; echo "exit=$?"
```

What happens:

1. Compose recreates only `chess_server` at the previous image tag (`--no-deps`:
   Postgres, Prometheus and Grafana stay up).
2. The old container gets SIGTERM: it stops accepting, `chess_draining` goes
   to 1, live games drain for up to 20 s (`CHESSCPP_DRAIN_TIMEOUT_S`), the
   outbox is flushed, and it exits 0. Compose waits up to 30 s
   (`stop_grace_period`) before SIGKILL.
3. The script polls `/api/ready` until 200 or `READY_TIMEOUT_S` (90 s).

| Exit | Meaning | Next |
|---|---|---|
| 0 | Previous version is ready | Verify (section 5) |
| 1 | Usage error, e.g. no previous version recorded | Roll back by hand: `CHESS_SERVER_VERSION=<v> docker compose -f deploy/compose.yaml up -d --no-deps chess_server`, then `deploy/rollback.sh adopt <v>` |
| 2 | The previous version did not get ready either | The cause is probably not the release (section 1, last rows). Look at `curl -s localhost:7878/api/ready`: its `checks` say which dependency fails. Escalate |

Rolling back more than one release: run `rollback` again; each successful
rollback pops one entry off the release history.

## 4. Database migrations: the caveat

Migrations are **additive (expand/contract)**: a release may add tables,
columns or indexes, and the old binary keeps working against the migrated
schema because it ignores what it does not know. Columns and tables are only
removed (the "contract" step) in a later release, after every version that
used them is out of the rollback window.

The guard rail cuts the other way too: on start, the storage layer
**refuses a schema newer than the binary knows**, and fails with
`ErrorCode::Schema` ("a migration failed or the schema is newer than this
program"). The old binary would then never become ready, and the rollback
fails with exit 2.

So:

- **Never ship a non-additive migration in a release you might need to roll
  back.** Split it: expand in release N, migrate data, contract in release N+1
  or later.
- If a release must contain one anyway, write down in the release notes that
  it **cannot be rolled back**, take a database backup right before the
  deploy (`docker compose -f deploy/compose.yaml exec postgres pg_dump -U chess chess > backup.sql`),
  and plan to roll forward.
- Restoring a backup to make a rollback possible loses every game written
  since the backup. That is a decision for the incident lead, not the default.

## 5. Verify against the SLO dashboards

On the "chess_server" dashboard (last 1 h, refresh 10 s):

- [ ] **Build version** shows the previous version; a purple "Deploys"
      annotation marks the switch.
- [ ] **Ready** is READY, **Draining** is no; "scrape up" is 1.
- [ ] **Move latency p99** is back under the dashed 50 ms line (allow 5 min: the
      panel uses a 5 m rate; the "p99 (1m)" series reacts sooner).
- [ ] **Availability (5m)** is ≥ 99.9% and the 5 m burn rate is below 1.
- [ ] **Errors by code**: `internal` is back to zero (client errors like
      `illegal_move` do not count).
- [ ] **Connections and games**: active games recover to the pre-incident level
      (clients reconnect after the drain).
- [ ] **DB latency p99**, **Engine up / restarts**, **Faults injected** look normal.
- [ ] Alerts at http://localhost:9090/alerts resolve (the fast burn-rate alert
      clears within minutes because of its 5 m window; the slow one within ~30 m).
- [ ] Note **Error budget remaining (28d)** before and after: it goes in the postmortem.

If the SLO panels do not recover within 15 minutes, the release was not the
cause: treat it as a new incident.

## 6. Communication

- **Before:** "Rolling back chess_server <bad> → <previous> because <alert /
  symptom>. Expect existing games to be drained; clients reconnect." Post it
  wherever incidents are tracked; name the incident lead.
- **During:** update at every state change (rollback started, ready, verified)
  or every 15 minutes, whichever comes first.
- **After:** "Rolled back to <previous> at <time UTC>. SLOs recovered at
  <time>. Budget spent: <x>%. <bad> is blocked until the postmortem's actions
  are done." Mark the bad version so nobody redeploys it.

## 7. Afterwards

1. Leave the bad image tagged so it can be reproduced locally; do not deploy it again.
2. Write a postmortem in `docs/ops/postmortems/` (blameless: timeline in
   UTC, impact in SLO terms and budget spent, detection, root cause, what went
   well, what went badly, actions with owners). Attach the dashboard
   screenshot and the `deploy/rollback.sh status` output.
3. If the error budget is exhausted (< 0), freeze feature releases until it
   recovers; only reliability fixes ship.
4. Fix forward on a branch, add a test that would have caught it, and ship
   it as a new version through `deploy/rollback.sh deploy`.
5. If this runbook was wrong or slow, fix this page in the same change.

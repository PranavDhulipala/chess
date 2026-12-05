# deploy/: running chess_server like a production service

> **UNVERIFIED: not run (no Docker available).** Nothing in this folder has
> been started with Docker. The YAML and JSON files were syntax-checked
> (PyYAML, `python -m json.tool`, a script that checks every recording rule
> the alerts and dashboard use is defined), and `rollback.sh` was exercised
> with `--dry-run` and with a stub `docker` against a local HTTP server.
> Expect small fixes the first time you run it for real; please fold them back in.

Track 12 (production operations): a Docker Compose stack with metrics,
SLO alerts and a dashboard, plus a deploy script with a readiness gate and
automatic rollback. See [`docs/ops/runbook-rollback.md`](../docs/ops/runbook-rollback.md)
for when and how to roll back, and `docs/ops/slo.md` for the SLOs themselves.

## What's here

| File | What it is |
|---|---|
| `compose.yaml` | `chess_server` + `postgres:16` + Prometheus + Grafana |
| `flags.json` | Feature flags mounted into the server (all faults off) |
| `flags.db-slow.json` | Same flags with `fault.db_latency_ms: 250`, for drills |
| `prometheus/prometheus.yml` | Scrapes `chess_server:7878/metrics` every 5 s |
| `prometheus/alerts.yml` | SLI recording rules, burn-rate alerts, latency/DB/engine/readiness alerts |
| `grafana/provisioning/` | Prometheus datasource (uid `prometheus`) and the dashboard provider |
| `grafana/dashboards/chess_server.json` | The `chess_server` dashboard |
| `rollback.sh` | `deploy <v>`, `rollback`, `adopt <v>`, `status`, `current`; `--dry-run` |
| `.release-history` | Written by `rollback.sh`; gitignored |

## The server image

The image is track 11's: `docker/server.Dockerfile`, tagged `chesscpp/server`
(the root `compose.yaml` builds the same image). `deploy/compose.yaml` does not
duplicate it; it builds it from that Dockerfile and tags it with
`CHESS_SERVER_VERSION` (default `latest`). To build a release by hand:

```sh
docker build -f docker/server.Dockerfile -t chesscpp/server:0.3.0 .
```

What the stack changes about how the image runs:

- `command:` replaces the image's CMD (`--bind 0.0.0.0 --port 7878 --db
  /var/lib/chess/games.db`): on chess_server's command line those would beat
  the `CHESSCPP_*` environment (defaults < file < env < CLI), and the stack
  wants Postgres from `CHESSCPP_DB`.
- The health check runs `/opt/chesscpp/bin/chess_client --port 7878 ready`
  (`GET /api/ready`: database and engine checks, 503 while draining) instead
  of the image's `/api/live` check.
- Track 11's hardening (uid 10001, read-only root, no capabilities) is kept.

## Starting the stack

From the repository root:

```sh
docker compose -f deploy/compose.yaml up -d
docker compose -f deploy/compose.yaml ps          # chess_server should become "healthy"
deploy/rollback.sh adopt 0.3.0                     # first time: record what is running
```

| URL | What |
|---|---|
| http://localhost:7878/api/ready | Readiness (200, or 503 with `{"status":..., "checks":...}`) |
| http://localhost:7878/api/live | Live games (liveness) |
| http://localhost:7878/api/version | Build version |
| http://localhost:7878/api/flags | Feature flags as the server sees them |
| http://localhost:7878/metrics | Prometheus metrics |
| http://localhost:9090 | Prometheus (`/alerts`, `/rules`, `/targets`) |
| http://localhost:3000 | Grafana: anonymous viewer, `admin`/`admin` to edit (set `GRAFANA_ADMIN_PASSWORD`) |

Settings you may want in a `deploy/.env` (gitignored): `POSTGRES_PASSWORD`,
`GRAFANA_ADMIN_PASSWORD`, `CHESS_PORT`, `CHESSCPP_LOG_LEVEL`, `CHESSCPP_THREADS`.

Shutdown is graceful: Compose sends SIGTERM, the server stops accepting,
drains games for up to `CHESSCPP_DRAIN_TIMEOUT_S=20` seconds, flushes the
outbox and exits 0. `stop_grace_period: 30s` leaves room for that before SIGKILL.

### Feature flags

`flags.json` is bind-mounted read-only at `/etc/chesscpp/flags.json`
and the server re-reads it when it changes. Edit it **in place**
(`cp deploy/flags.db-slow.json deploy/flags.json` keeps the inode); an editor
that saves by writing a new file and renaming it breaks a single-file bind
mount, and the container keeps seeing the old file. To mount a different file,
set `CHESS_FLAGS_FILE=./<file>` (paths are relative to `deploy/`); that recreates the container.

## Track 11's root `compose.yaml`

Use one or the other, not both: the root `compose.yaml` runs the same image as
a service called `server` with SQLite (plus `analyzerd`); this stack runs it as
`chess_server` with Postgres, Prometheus and Grafana. Combining the two files
would start two servers.

## Deploying and rolling back

```sh
deploy/rollback.sh deploy 0.3.1     # recreate chess_server at 0.3.1, wait for /api/ready,
                                    # roll back to the current version if it never gets ready
deploy/rollback.sh rollback         # back to the previous recorded version, same gate
deploy/rollback.sh status           # history, container, readiness, /api/version
deploy/rollback.sh --dry-run deploy 0.3.1   # print the commands, change nothing but
                                            # deploy/.release-history.dry-run
```

`deploy` exits 0 when the new version is ready, 1 when it failed and the old
version is back, 2 when even the rollback failed (page a human). Options are
environment variables (`DOCKER`, `READY_TIMEOUT_S`, `READY_CHECK=http|health`,
...); see the header of `rollback.sh`.

The version lives in the release history, not in a file Compose reads. A plain
`docker compose up -d` uses `CHESS_SERVER_VERSION` from your shell or the
default 0.3.0, so for ad-hoc commands run
`export CHESS_SERVER_VERSION=$(deploy/rollback.sh current)` first.

## Demo: a rollback, start to finish

1. **Baseline.** Build and start 0.3.0, record it, open the dashboard
   (http://localhost:3000, "chess_server"). Put some load on it (e.g. a few
   `chess_client` games or the track 12 load generator) so the SLO panels have data.

   ```sh
   docker build -f docker/server.Dockerfile -t chesscpp/server:0.3.0 .
   docker compose -f deploy/compose.yaml up -d
   deploy/rollback.sh adopt 0.3.0
   ```

2. **A release that never becomes ready → automatic rollback.** Make a "bad"
   0.3.1 that exits at start (setting `ENTRYPOINT` also clears the base image's `CMD`):

   ```sh
   printf 'FROM chesscpp/server:0.3.0\nENTRYPOINT ["/opt/chesscpp/bin/chess_client", "--port", "1", "ready"]\n' \
     | docker build -t chesscpp/server:0.3.1 -
   READY_TIMEOUT_S=45 deploy/rollback.sh deploy 0.3.1; echo "exit=$?"   # expect exit=1
   deploy/rollback.sh status                                           # current: 0.3.0
   ```

   The script logs the last `/api/ready` answer, puts 0.3.0 back, and the
   history shows `deploy 0.3.1 failed` then `auto-rollback 0.3.0 ok`. On the
   dashboard, "Build version over time" shows a gap and 0.3.0 again; the
   purple "Deploys" annotations mark each switch.

3. **A release that is ready but breaks the SLO → manual rollback.** Tag a
   "slow" 0.3.2 and deploy it with the slow-DB flags, standing in for a
   performance regression that ships with the release:

   ```sh
   docker tag chesscpp/server:0.3.0 chesscpp/server:0.3.2
   CHESS_FLAGS_FILE=./flags.db-slow.json deploy/rollback.sh deploy 0.3.2   # ready: exit 0
   ```

   Within minutes: "DB latency p99 by op" passes 100 ms, "Move latency p99"
   crosses the dashed 50 ms line, "Faults injected" shows the DB latency fault, and
   Prometheus shows `ChessFaultInjectionActive`, then `ChessDbSlow` (5 m) and
   `ChessMoveLatencyHigh` (10 m) at http://localhost:9090/alerts. Follow the
   runbook: it started with a deploy, so roll back first and debug later.

   ```sh
   deploy/rollback.sh rollback          # 0.3.2 -> 0.3.0, normal flags.json again
   ```

4. **Verify.** "Build version" reads 0.3.0, the latency panels fall back
   under the threshold, the alerts resolve, and "Error budget remaining" shows
   what the incident cost. Write the postmortem in `docs/ops/postmortems/`.

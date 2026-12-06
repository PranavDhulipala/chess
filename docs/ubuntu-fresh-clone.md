# From a fresh clone on Ubuntu 24.04

Everything you need to build, test and run ChessCpp on a fresh Ubuntu 24.04
machine (native or WSL), plus the checks that could not be run when the
course was written. Every command below was checked against
`CMakePresets.json`, `tools/setup-ubuntu.sh` and `pyproject.toml`.

## 1. Packages

`tools/setup-ubuntu.sh` installs the compilers, CMake, Qt 6, the libraries
(GoogleTest, Google Benchmark, Asio, SQLite, nlohmann-json, OpenSSL, libpqxx,
Protobuf/gRPC, libsystemd) and Stockfish, and makes GCC 14 the default. It
uses `sudo apt-get`, so it asks for your password:

```bash
git clone --recurse-submodules https://github.com/PranavDhulipala/chess.git ChessCpp
cd ChessCpp
bash tools/setup-ubuntu.sh
```

`setup-ubuntu.sh` also installs the apt Stockfish. To use Stockfish 17 from
the submodule instead (the version the tests were written against), build it
and leave `CHESSCPP_STOCKFISH` unset. CMake then finds it on its own:

```bash
git submodule update --init third_party/stockfish   # if you cloned without --recurse-submodules
bash tools/build-stockfish.sh                       # third_party/stockfish/src/stockfish
```

Track 11 (security and release engineering) recommends a few more packages:

```bash
sudo apt-get install -y clang-19 diffoscope docker.io docker-compose-v2
sudo apt-get install -y libseccomp-dev     # optional
sudo usermod -aG docker "$USER"             # then log out and in again, to use docker without sudo
```

- `clang-19` is what the `linux-clang` and `linux-clang-fuzz` presets use
  (`clang++-19`). Ubuntu's default clang 18 is not enough for them.
- `diffoscope` gives a readable diff when `tools/check-reproducible.sh`
  finds two builds that differ.
- `docker.io` and `docker-compose-v2` build and run the images in `docker/`
  with `compose.yaml`.
- `libseccomp-dev` is optional.

**Optional: the CUDA toolkit** (track 10, an NVIDIA GPU with its driver).
Install NVIDIA's CUDA toolkit for Ubuntu 24.04 (from NVIDIA's apt
repository, or `sudo apt-get install nvidia-cuda-toolkit`) so that `nvcc`
is on `PATH`. Without it the default build skips the CUDA backend
(`CHESSCPP_CUDA=AUTO`). The `linux-gcc-cuda` preset sets it to `ON` and
fails if `nvcc` is missing.

## 2. Build and test

Build inside the Linux filesystem (`~/...`), not under `/mnt/c`: it is many
times faster on WSL.

```bash
export CHESSCPP_STOCKFISH=/usr/games/stockfish   # the Stockfish tests use it; set it before configuring
cmake --preset linux-gcc
cmake --build --preset linux-gcc -j
ctest --preset linux-gcc
```

Every test should pass. Some skip with a message when an optional part is
missing, for example the PostgreSQL tests without `CHESSCPP_PG_URL`, or the
CUDA tests without a GPU.

- One track: `ctest --preset linux-gcc -L track9`.
- With CUDA: `cmake --preset linux-gcc-cuda && cmake --build --preset linux-gcc-cuda -j && ctest --preset linux-gcc-cuda`.
- Other presets: `linux-gcc-debug`, `linux-gcc-asan`, `linux-gcc-tsan`,
  `linux-gcc-coverage`, `linux-gcc-shared`, `linux-clang`,
  `linux-clang-fuzz`, `linux-clang-tidy` (the clang ones need `clang-19`).

## 3. Run the app

```bash
./build/linux-gcc/src/ui/ChessCpp
```

The app finds Stockfish through `CHESSCPP_STOCKFISH`, then `engine/` next
to the program, then `PATH`, then `/usr/games/stockfish`. Without Stockfish
it still runs: our own engine (track 9) plays and coaches. Choose the
opponent under **Play against** (Stockfish or the ChessCpp engine). The
**Engine** menu sets our engine's threads and turns NNUE on or off. The
bundled network `data/nnue/chesscpp-768.nnue` is copied next to the app at
build time.

- **Games** tab: every finished game is saved in
  `~/.local/share/ChessCpp/games.db`. You can replay games there and
  import or export PGN.
- **Play online…**: play on a `chess_server` (track 8). For example, run
  `./build/linux-gcc/src/net/chess_server --port 7878`, then connect from
  two copies of the app.

Headless check (no display):

```bash
cd build/linux-gcc/src/ui
QT_QPA_PLATFORM=offscreen ./ChessCpp --screenshot out.png --opponent own --moves e2e4,g1f3
QT_QPA_PLATFORM=offscreen ./ChessCpp --screenshot games.png --tab 3     # the Games tab
```

## 4. Python (track 10C)

```bash
python3 -m venv .venv
. .venv/bin/activate
pip install .                       # builds the chesscpp extension (scikit-build-core, pybind11)
pip install pytest numpy
python -c "import chesscpp; print(len(chesscpp.Position().legal_moves()))"
pytest python/tests
```

To use the CMake build tree instead of a wheel: configure with
`-DPython_EXECUTABLE=$PWD/.venv/bin/python` (after `pip install pybind11 numpy pytest`
in the venv), then `PYTHONPATH=build/linux-gcc/python pytest python/tests`.

## 5. Release-engineering tools (track 11)

- `tools/check-hardening.sh --dir build/linux-gcc` checks the ELF binaries
  for PIE, full RELRO, NX, stack canaries, FORTIFY and CET.
- `tools/check-reproducible.sh` builds HEAD twice in two directories and
  compares the `.deb` byte for byte (Linux; uses `diffoscope` if installed).
- `tools/release.sh 0.3.0` is a dry run of a release (version bump, changelog,
  tag). `--apply` commits and tags, but never pushes.

## 6. Operations (track 12)

The server exposes Prometheus metrics, readiness and traces, and drains
gracefully on SIGTERM. Run it with a flags file so you can change feature
flags and inject faults while it runs:

```bash
B=build/linux-gcc/src/net
echo '{}' > /tmp/flags.json
$B/chess_server --port 7878 --db /tmp/chess.db --flags-file /tmp/flags.json                 --log-format json --pbkdf2-iterations 1000 &
curl -s localhost:7878/api/ready       # 200 and the health checks as JSON
curl -s localhost:7878/metrics | grep '^chess_'
$B/chess_client --port 7878 ready      # the same check the compose healthcheck uses
```

Every option also comes from `CHESSCPP_<NAME>` or a config file; run
`chess_server --help` to see the layers.

**Load generator.** `chess_load` plays random games through two clients per
slot and reports moves/s and latency percentiles:

```bash
$B/chess_load --port 7878 --games 32 --duration 20
```

The numbers for the reference machine are in `docs/labs/track12-ops.md`.
For drills (a slow database, an engine crash loop, dropped connections) see
`docs/ops/drills.md`.

**Monitoring stack (Docker).** `deploy/compose.yaml` runs the server image
from `docker/server.Dockerfile` (track 11) with Prometheus (alerts from
`docs/ops/slo.md`) and Grafana (a provisioned dashboard):

```bash
docker compose -f deploy/compose.yaml up -d --build
docker compose -f deploy/compose.yaml ps        # chess_server becomes "healthy"
```

Prometheus is on http://localhost:9090 and Grafana on http://localhost:3000.
`deploy/rollback.sh` shows a readiness-gated deploy with automatic rollback;
see `deploy/README.md`.

## 7. First checked on native Ubuntu 24.04 (December 2026)

All seven checks below passed on a native Ubuntu 24.04 machine with an RTX
3070 (driver 535, Ubuntu's `nvidia-cuda-toolkit` 12.0), after small fixes.
What to know when you repeat them:

- **ROS on the machine:** a sourced ROS sets `PYTHONPATH`, and its pytest
  plugins load into a venv's pytest. Run the venv's pytest with
  `env -u PYTHONPATH pytest python/tests`.
- **The analyzerd socket directory:** without `sudo chown 10001 run`,
  `chmod 1777 run` lets the container create the socket (host clients then
  can't connect; use `docker compose exec analyzerd chess_analyze ping`).
- **Ports already taken** (another Prometheus or Grafana):
  `PROMETHEUS_PORT=9190 GRAFANA_PORT=3300 docker compose -f deploy/compose.yaml up -d --build`;
  for PostgreSQL publish another host port (`-p 127.0.0.1:5433:5432`) and put it in `CHESSCPP_PG_URL`.
- **`chess_load` against the stack:** add `--think-ms 50`, or the server's
  per-connection rate limit (50/s) rejects most moves.
- **perf:** `sudo sysctl kernel.perf_event_paranoid=1` first (Ubuntu's default is 4).

The checks:

1. **CUDA**: with `nvcc` and an NVIDIA GPU, run
   `cmake --preset linux-gcc-cuda && cmake --build --preset linux-gcc-cuda -j`,
   then `ctest --preset linux-gcc-cuda -L track10` (the `NnueCuda.*`
   tests must run, not skip) and
   `build/linux-gcc-cuda/benchmarks/nnue_bench --benchmark_filter='Batch|Cuda'`.
2. **Python tests**: section 4. The reference WSL had no `python3-dev`.
3. **Docker images**: `docker compose build` and then `docker compose up -d`.
   The server listens on `http://127.0.0.1:7878/`. Also check
   `docker compose ps` and the logs.
4. **Live PostgreSQL**: start a throwaway server, for example
   `docker run -d --name chess-pg -e POSTGRES_PASSWORD=pw -e POSTGRES_DB=chesscpp_test -p 127.0.0.1:5432:5432 postgres:16`.
   Then
   `CHESSCPP_PG_URL=postgresql://postgres:pw@127.0.0.1/chesscpp_test ctest --preset linux-gcc -L track12`.
   The PostgreSQL cases run instead of skipping. The backend is built
   only if `libpqxx-dev` is installed. `compose.yaml` has no PostgreSQL
   service yet.
5. **clang-19 presets**: `linux-clang` and `linux-clang-fuzz`, once `clang-19`
   is installed.
6. **perf and rr on WSL**: the profiling and record/replay labs. WSL kernels
   often lack the perf events they need, so check on native Linux if they fail.
7. **The track 12 monitoring stack**: section 6's `docker compose -f deploy/compose.yaml up -d --build`.
   Check that Prometheus shows the `chess_server` target as up, the Grafana
   dashboard has data under `chess_load`, and that `deploy/rollback.sh`
   rolls a bad version back. None of `deploy/` has run yet.

## 8. Next work on this machine: 10D and track 14

10D has started: see [course/track10d.md](../course/track10d.md) and
[docs/labs/track10d.md](labs/track10d.md). Track 14 is planned in
[ROADMAP.md](../ROADMAP.md) and not started.

1. Once section 7 passes (CUDA above all), install PyTorch with CUDA in a venv
   (`pip install torch` from the PyTorch site's CUDA selector) and check
   `python -c "import torch; print(torch.cuda.is_available())"`.
2. **10D, self-play retraining:** start with the C++ self-play generator
   (our engine, fixed nodes per move, positions labelled with score and
   result), then a PyTorch trainer that exports the existing `.nnue` format,
   then the SPRT gate against PeSTO (`chess_match --sprt`). The baseline to
   beat is in `docs/labs/track09.md`, section 6.
3. **Track 14, AlphaZero-style:** needs ONNX Runtime with the CUDA execution
   provider (or LibTorch) as a new optional dependency, found with
   `find_package(... QUIET)` like the others.

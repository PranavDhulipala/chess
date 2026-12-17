# Chess

A chess app in modern C++ (C++23). The Qt 6 desktop app plays and coaches
with Stockfish or with its own Chess engine, and turns a plan typed or
spoken in plain English into moves.

**[Play in your browser (lite)](https://pranavdhulipala.github.io/chess/)**:
the Chess engine, no install. See [Browser build](#browser-build).

- **Play** Stockfish or the Chess engine at eleven strength levels, as
  either side, with clocks, take back and redo, switching sides mid-game,
  and the engine playing one side, both or neither. Games are saved and
  opened as PGN files (Game > Save game…, Open game…).
- **A coach** that grades every move you make (!! brilliant to ?? blunder)
  from the engine's win-chance loss, shows the best move, draws hints as
  arrows and ranks every legal move from best to worst.
- **The Plan box**: each side keeps a list of plans in words ("hunt their
  queen", "rooks out first"): add and delete lines, then click Plan. A local
  language model (Ollama) turns each side's lines into rules, the board
  checks them, and the engine plays the best moves that follow them (White:
  "only rooks and bishops", Black: "only the queen and knights"). The
  box shows the progress and what the plan costs, and comments on how it is
  going. Voice input through whisper.cpp.
- **Play a friend online** (Game > Play a friend online…): pick a colour and
  a time control, send the invite link; your friend opens it in the browser
  or pastes it into the app. Moves are numbered and signed with a secret
  that only the link carries; a dropped connection catches up on reconnect,
  and the host's app keeps both clocks (and reopens the game after a restart
  or a page reload). When the other app goes quiet for 15 seconds, the status
  says you're waiting for your friend to reconnect. No coach, hints or
  take-backs.
- **Position editor**, with Play from here.
- **Position from a screenshot**: paste (Ctrl+V) or drop a screenshot of a
  2D board (lichess, chess.com, this app) on the Position editor. It finds
  the board, reads each square with a small neural network and guesses which
  side is at the bottom; fix any square, pick who moves and play from there.
- **The Chess engine**, its own: alpha-beta with a lock-free transposition
  table, Lazy SMP, MultiPV, PeSTO or NNUE evaluation (scalar, AVX2, optional
  CUDA). The network is
  trained by our own trainer, hand-written backpropagation on the GPU (CUDA)
  or the CPU (`nnue_train`, see
  [Training the network](#training-the-network)).

## Architecture

```text
ui      Qt 6: MainWindow, PlayPanel, PlanPanel, PositionEditor, ScriptRunner
 │ commands ▼                 ▲ GameListener (always on the UI thread)
llm     planner, judge, commentary: words → strategy rules (no Qt)
 │
app     GameController (state machine), clocks, undo/redo, coach, plans (no Qt)
 │ IEngine ▼                  ▲ Executor::post (engine thread → UI thread)
engine  UciEngine (Stockfish)            search  OwnEngine ── nnue
 │                                        │
core    Position, Game, notation, PGN, perft: the rules, no dependencies
```

Dependencies point down; nothing below `ui` includes Qt, so the game logic
is tested with fake engines and a manual clock.

## Code map

Headers are in `include/<area>/`, sources and the area's `CMakeLists.txt` in
`src/<area>/`.

```text
core       the rules of chess: positions, moves, FEN, SAN, PGN, perft
engine     IEngine, UCI parsing, UciEngine (Stockfish as a child process)
platform   child processes and pipes (Windows and POSIX)
app        game logic without Qt: GameController, coach, plans, strategies, clocks, PGN files
llm        strategies in words: planner, judge, commentary
ui         the Qt 6 app; main.cpp lists the --screenshot flags
online     play a friend without Qt: invite links, signed messages, numbered moves, the host's clocks
net        online play's transport: MQTT (MQTT-C) over Qt WebSockets
search     our engine: search, evaluation, transposition table (+ the bundled NNUE network)
nnue       NNUE evaluation: scalar, AVX2, CUDA; train/ the trainer, nnue_train (CPU and CUDA)
vision     screenshot to position: board finder, square classifier (+ its weights), vision_train
tests      tests/<area>/: one GoogleTest program per area, golden files; bench/ (Google Benchmark)
web        the browser build's page and service worker (see Browser build)
```

## Build and run (Linux)

You need CMake 3.24+, a C++23 compiler (GCC 14+, Clang 19+ or Visual Studio 2022 17.7+) and Qt 6.5+ (built and tested with Qt 6.12).
On Ubuntu 24.04, [scripts/setup-ubuntu.sh](scripts/setup-ubuntu.sh)
installs them (it uses `sudo`).

```bash
git clone --recurse-submodules https://github.com/PranavDhulipala/chess.git && cd chess
cmake -S . -B build/linux-gcc -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_CXX_COMPILER=g++ -DCMAKE_PREFIX_PATH=$HOME/Qt/6.12.1/gcc_64
cmake --build build/linux-gcc -j$(nproc)
build/linux-gcc/src/ui/Chess
```

`CMAKE_PREFIX_PATH` points at Qt; leave it out for a system Qt
(`qt6-base-dev`). With Ninja and a system Qt the presets work too:
`cmake --preset linux-gcc && cmake --build --preset linux-gcc`. Without Qt,
everything except the app still builds. On Windows:
`cmake --preset vs2022 -DCMAKE_PREFIX_PATH=C:/Qt/6.12.1/msvc2022_64`, then
`cmake --build --preset release`.

**Stockfish.** `third_party/stockfish` is a submodule pinned to Stockfish
17, the version the tests expect. Build it with clang (GCC 15 with LTO fails
to link its embedded network):

```bash
COMP=clang bash scripts/build-stockfish.sh
```

CMake then finds it by itself; another one can be given with
`-DCHESS_STOCKFISH=/path/to/stockfish` or the `CHESS_STOCKFISH`
environment variable. Without Stockfish, the Chess engine plays and coaches.

**Optional, for strategies in words:**

- [Ollama](https://ollama.com) with `ollama pull qwen3:8b` (about 5 GB). The
  app starts `ollama serve` itself if nothing answers on `localhost:11434`.
  Another model: `CHESS_LLM_MODEL`; another server: `CHESS_OLLAMA_URL`.
- [whisper.cpp](https://github.com/ggerganov/whisper.cpp) for the *Speak*
  button: `arecord` (alsa-utils) on `PATH`, plus
  `~/.local/src/whisper.cpp/build/bin/whisper-cli` and
  `~/.local/src/whisper.cpp/models/ggml-base.en.bin` (or set
  `CHESS_WHISPER` and `CHESS_WHISPER_MODEL`).

Google Benchmark and CUDA are used when installed.

**Online play** speaks MQTT through
[MQTT-C](https://github.com/LiamBindle/MQTT-C) (MIT, vendored in
`third_party/mqtt-c`) over Qt WebSockets (`aqt install-qt ... -m qtwebsockets`,
or `qt6-websockets-dev`); the app needs it, the libraries and their tests don't.
The relay is EMQX's free public broker (`wss://broker.emqx.io:8084/mqtt`;
`--broker` on the desktop, `?broker=` in the browser picks another). Anyone
can read a public broker's messages: the secret keeps others from moving
for you, it doesn't hide the game.

**Online clocks.** The host's app is the source of truth. It saves the room,
the moves, the result and the running clock's deadline (wall-clock time) on
every change, so after a restart the time it was closed has counted against
the side to move, as on a board, and a flag that fell meanwhile ends the game.
The guest estimates the host's clock with NTP's four timestamps over the same
room and runs its clock display from when the host read it rather than from
when the message arrived (`OnlineTimeSync` in `tests/online` measures it over
uneven and jittery delays; over EMQX the display went from about 330 ms off
to under 10 ms). The probes double as the guest's heartbeat (every 5 seconds,
untimed games too), so either side can tell its friend's app has gone quiet:
nothing heard for 15 seconds while its own link is up.

- *Now:* a move is timed when the host receives it, and a flag falls on the
  host's clock. A host that is offline while the guest thinks therefore
  charges the guest for the outage, until the move gets through.
- *Proposal, not built: crediting moves played during a host outage.* The
  guest would stamp its move with the host time it was played (its clock plus
  the offset estimate, taking the late end of the ±round-trip/2 uncertainty).
  The host would credit `arrival - max(stamp, outage start, position sent)`,
  only for an outage it saw itself (disconnected or closed), up to a cap that
  is still open: a fixed 2 minutes would be most of a 3-minute blitz clock, so
  the cap probably has to scale with the time control. If the guest's
  flag had fallen before the stamp, the loss stands. While the host is
  offline, and for a few seconds after it reconnects, a guest's flag is
  provisional: the timeout is published only if no move arrives whose
  credited time leaves the clock above zero. A published result is final.

**Headless smoke test.** The app can screenshot itself without a display:

```bash
QT_QPA_PLATFORM=offscreen build/linux-gcc/src/ui/Chess --screenshot shot.png --moves e2e4,e7e5 --rank
```

## Browser build

A lite version of the app runs in the browser, built with Qt for
WebAssembly and published to GitHub Pages by
[.github/workflows/pages.yml](.github/workflows/pages.yml) on every push to
`main`.

- **In:** the board, playing either side, switching sides, the engine on
  one side, both or neither, clocks, take back, hints, good moves and move
  grades, the position editor, Save/Open game (a
  download and an upload). The engine is ours (PeSTO, or NNUE from the
  Engine menu), searching on worker threads.
- **Out:** Stockfish (a browser can't start another program), the Plan
  box and voice (they need a local language model), CUDA and AVX2, the
  trainer and the command-line programs.

Building it needs Emscripten 5.0.5 (the version Qt 6.12 is built with), a
desktop Qt 6.12.1 for its tools (moc, rcc) and Qt 6.12.1 for WebAssembly.
The page downloads the app whole before it starts, and a WebAssembly build
links Qt statically, so whatever Qt reaches on its own ships too: time
zones, screen-reader support, document formats, unused widgets.
[scripts/build-qt-wasm.sh](scripts/build-qt-wasm.sh) builds Qt from source
for size with those switched off (about an hour, once), which takes the
download from 7.6 to 4.8 MB (gzip; 21 to 11 MB raw). The prebuilt Qt
(`aqt install-qt all_os wasm 6.12.1 wasm_multithread -m qtwebsockets`)
works too, just bigger.

```bash
git clone https://github.com/emscripten-core/emsdk.git ~/.local/src/emsdk
~/.local/src/emsdk/emsdk install 5.0.5 && ~/.local/src/emsdk/emsdk activate 5.0.5
source ~/.local/src/emsdk/emsdk_env.sh
bash scripts/build-qt-wasm.sh ~/Qt/6.12.1/wasm_trimmed
~/Qt/6.12.1/wasm_trimmed/bin/qt-cmake -S . -B build/wasm -G "Unix Makefiles" \
      -DCMAKE_BUILD_TYPE=Release -DQT_HOST_PATH=$HOME/Qt/6.12.1/gcc_64
cmake --build build/wasm -j$(nproc)
python3 -m http.server 8000 --bind 127.0.0.1 --directory build/wasm/src/ui
```

Then open <http://localhost:8000/>. With Emscripten, CMake sets
`CHESS_WEB` and builds only what the browser needs. The engine's threads
need `SharedArrayBuffer`, so the page must be cross-origin isolated: GitHub
Pages and simple static servers can't send the COOP/COEP headers for that,
so `web/coi-serviceworker.js` adds them and reloads the page once. A server
that sends them itself works too.

## Tests

```bash
ctest --test-dir build/linux-gcc -j$(nproc)
ctest --test-dir build/linux-gcc -L search        # one area
```

Each test carries its area as a label: `core`, `engine`, `app`, `llm`,
`search`, `nnue`, `vision`, `ui`. The Stockfish tests use the submodule's
build (or `CHESS_STOCKFISH`); the language-model tests use a scripted
fake, so neither Ollama nor a GPU is needed. The vision tests that measure
accuracy on held-out piece sets need `scripts/fetch-piece-sets.sh` first,
or they skip. Presets add sanitizers
(`linux-gcc-asan`, `linux-gcc-tsan`), coverage and clang-tidy.

## Training the network

`nnue_train` trains the engine's network (768 → 2×256 → 32 → 1) from
scratch, all in C++: positions from seeded random games, a material +
piece-square labeller, hand-written backpropagation and Adam, quantization,
and the `.nnue` file the engine loads. It trains on the GPU (CUDA) when there
is one, else on the CPU. Clang compiles the CUDA code, so nvcc isn't needed:

```bash
cmake -S . -B build/linux-gcc -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_CXX_COMPILER=g++ -DCMAKE_PREFIX_PATH=$HOME/Qt/6.12.1/gcc_64 \
      -DCMAKE_CUDA_COMPILER=clang++ -DCMAKE_CUDA_ARCHITECTURES=86 \
      -DCUDAToolkit_ROOT=/usr/local/cuda-12.5
cmake --build build/linux-gcc -j$(nproc) --target nnue_train
build/linux-gcc/src/nnue/train/nnue_train --out my.nnue
```

```text
nnue_train --out my.nnue --device cpu --threads 8        on the CPU
nnue_train --out my.nnue --positions 1000000 --epochs 20 more data
nnue_train --write-data train.cctd --positions 1000000   generate and label only (32 bytes a position)
nnue_train --data train.cctd --out my.nnue               train on a data file
```

The same seed gives the same file: on the CPU for any thread count, on the
GPU run to run.

## Training the screenshot reader

`vision_train` trains the square classifier (empty, or one of the 12
pieces) on synthetic boards drawn with Qt: lichess's piece sets and the
app's own glyphs, many board colours, highlights, arrows, coordinates,
window panels, blur, JPEG and noise. The network is small (216 KB): a dense
layer shared by the 25 patches of a 24×24 square, then 1600 → 128 → 13,
trained with the NNUE trainer's dense layers and Adam. The piece sets are
downloaded into a cache, never committed. Two sets (staunty, tatiana) are
held out to measure accuracy, per square and over whole screenshots:

```bash
bash scripts/fetch-piece-sets.sh                 # into ~/.cache/chess-vision/pieces
cmake --build build/linux-gcc -j$(nproc) --target vision_train
build/linux-gcc/src/vision/vision_train --out src/vision/chess-squares.cvsn
```

Options: `--boards 20000 --epochs 12 --test-sets staunty,tatiana --threads 8
--seed 1 --pieces DIR`. The same seed gives the same file for any thread
count. Check a screenshot without the GUI:
`Chess --screenshot out.png --paste-image board.png`.

## License

MIT, see [LICENSE](LICENSE). Stockfish is GPL-3.0 and is not part of this
repository: it is a submodule you build separately.
[web/coi-serviceworker.js](web/coi-serviceworker.js) is by Guido Zuidhof,
MIT (its licence is at the top of the file).

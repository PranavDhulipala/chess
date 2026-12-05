# ChessCpp threat model

Status: written for track 11. Update it whenever a trust boundary changes
(a new listener, a new file format, a new child process, a new dependency).

Method: draw the data flows, mark where data crosses from less trusted to
more trusted code (a **trust boundary**), and for each element ask the six
STRIDE questions: **S**poofing, **T**ampering, **R**epudiation,
**I**nformation disclosure, **D**enial of service, **E**levation of
privilege. Each threat gets a mitigation that exists (with where it lives)
or an explicit "accepted" / "open" with the reason.

## 1. System and data flows

```text
                       ┌──────────────────────── user's machine ─────────────────────────┐
  PGN / FEN files ───► │ ChessCpp (Qt app) ──pipes(UCI)──► engine process (Stockfish)    │
  lessons.json (res)   │      │  settings (QSettings), SQLite/JSON storage (track 12)    │
                       └──────┼──────────────────────────────────────────────────────────┘
                              │
                       ┌──────┼─────────────── server (Linux) ───────────────────────────┐
  local users ──Unix──►│ chess_analyzerd ──pipes(UCI)──► engine process (sandboxed)      │
   socket (text proto) │      ├── dlopen ──► plugins (*.so, C ABI)                       │
                       │      └── mmap ───► opening book (book.bin)                      │
                       │ systemd: socket activation, DynamicUser, hardening directives   │
                       └─────────────────────────────────────────────────────────────────┘
                       ┌──────────────────── chess_server (track 8) ─────────────────────┐
  network ──TCP/TLS───►│ one port: binary frames | HTTP (/api/*) | WebSocket (spectate)  │
  (clients, browsers)  │   GameService ─► accounts (PBKDF2), sessions, SQLite games      │
  LAN ──UDP multicast─►│   discovery announcements (optional, --announce)                │
                       └─────────────────────────────────────────────────────────────────┘
  release pipeline: GitHub Actions ─► .deb, zip, container images, SBOM, cosign signatures
```

Trust boundaries (TB):

| # | Boundary | Less trusted side | More trusted side |
|---|---|---|---|
| TB1 | files the user opens (PGN, FEN, JSON import) | file contents (downloaded from anywhere) | the app's parsers |
| TB2 | UCI pipes | engine process output | the app / daemon |
| TB3 | daemon Unix socket | any local user allowed to connect | the daemon |
| TB4 | plugin directory | `.so` files | the daemon's address space |
| TB5 | network: TCP (binary protocol, HTTP, WebSocket), TLS, UDP discovery | anyone who can reach the port | chess_server |
| TB6 | build and release | dependencies, CI runners, actions | the artifacts users install |
| TB7 | the user's own data at rest | other local users, backups | settings, game database |

## 2. Assets

- Integrity and availability of the analysis service (users rely on it).
- The user's game database and settings (privacy: who played what, when).
- Secrets of chess_server: the TLS private key, account password hashes,
  session tokens (a token is a login).
- The release artifacts and the signing identity (supply chain).
- The host itself: a compromise of the daemon must not become root.

## 3. STRIDE per element

### 3.1 Desktop app (Qt)

| | Threat | Mitigation |
|---|---|---|
| S | A crafted file pretends to be a lesson or a saved game | Lessons are compiled-in Qt resources; user files are only *data* (PGN/FEN/JSON), never code. |
| T | A PGN/FEN file corrupts memory in the parser | Bounded parsers returning `std::expected`; fuzzed (`fuzz_pgn`, `fuzz_fen`) with ASan/UBSan; corpus replayed in CTest. |
| R | n/a (single user) | accepted |
| I | Crash reports leak game data | Crash handler is opt-in (`CHESSCPP_CRASH_DIR`), writes locally only; telemetry is a design, not code (docs/security/telemetry.md). |
| D | A huge or deeply nested PGN hangs or exhausts memory | `fuzz_pgn` caps input at 64 KiB per run and found no hang; the parser is iterative (variation depth is a counter, not recursion). Open: a size limit for the open-file dialog path (accepted: a local user DoS-ing themselves). |
| E | The engine executable is swapped for malware | The user picks the engine; the app runs it with the user's rights. Accepted on the desktop; on Linux the sandbox option limits what it can do. |

### 3.2 Engine process (UCI over pipes) — TB2

The engine is a big C++ program that we did not write, parsing input we
send and (for some engines) network-downloaded neural networks. Treat it as
potentially compromised.

| | Threat | Mitigation |
|---|---|---|
| S | Another program answers instead of the engine | We spawn it ourselves, by path; no PATH search when a path is given. |
| T | Engine output crafted to confuse the parser (huge numbers, injected "bestmove" in a long line) | `ChildProcess::read_line` cuts lines at 64 KiB and **drops the rest of the line** (so its tail can't pose as a new command); `parse_info` bounds `multipv` (1..256), rejects negative depth, cuts the pv at 256 moves (`src/engine/uci.cpp`). |
| R | n/a | |
| I | The engine reads our files or opens a network connection | **Sandbox** (`security::Sandbox`, Linux, `UciEngine::Options::sandbox`, `chess_analyzerd --sandbox-engine`): seccomp allowlist without `socket`/`connect`/`ptrace`/`kill`; optional user+network namespace. File reads are still allowed (the engine needs its own files); see "open" below. |
| D | The engine hangs or floods us | Search deadlines + kill + restart (track 4); bounded line queue (4096 lines); line length limit. |
| E | Engine exploited → acts with our privileges | Capabilities dropped (bounding, ambient, effective/permitted/inheritable), `PR_SET_NO_NEW_PRIVS`, seccomp, `PR_SET_PDEATHSIG`. The daemon runs as a `DynamicUser` under systemd. |

Open: a Landlock (or mount namespace) rule set so the engine can read only
its own directory; on Windows, an AppContainer or a restricted token plus a
job object (`JOB_OBJECT_LIMIT_ACTIVE_PROCESS`, kill-on-close).

### 3.3 chess_analyzerd socket protocol — TB3

Text, one request per line, over a Unix socket (`/run/chess-analyzerd.sock`,
mode set by the systemd socket unit).

| | Threat | Mitigation |
|---|---|---|
| S | Any local user talks to the daemon | Socket file permissions (systemd `SocketMode=`, `SocketGroup=`); `SO_PEERCRED` can identify the peer. Accepted: analysis is not sensitive. |
| T | Malformed requests: NUL bytes, escape sequences, giant FENs, integer overflow in `movetime=` | `parse_request` (track 11 edits): printable ASCII only, FEN field ≤ 128 chars of the FEN alphabet, UCI-shaped moves, `from_chars` with range checks; `LineBuffer` max line 8 KiB. Fuzzed by `fuzz_daemon_protocol`. |
| R | Who asked for what? | Structured logs (journald) with the client fd; `stats`. Open: log the peer uid from `SO_PEERCRED`. |
| I | One client sees another's results | One reply stream per connection, in order; no shared state besides the opening book. |
| D | Slowloris, pipelining floods, clients that never read | `max_clients`, `max_pipelined`, `max_in_flight`, `max_output` (drop slow readers), idle timeout (track 6). |
| E | A request makes the daemon run code | No eval, no paths in requests; plugins are loaded only at start-up from a root-owned directory. |

### 3.4 Plugins (dlopen, C ABI) — TB4

| | Threat | Mitigation |
|---|---|---|
| S/T | A malicious `.so` in the plugin directory | The directory is `/usr/lib/chesscpp/plugins`, root-owned, installed by the package. Loading a plugin **is** running its code: there is no sandbox inside one process. |
| D | A plugin crashes or loops | ABI version check; `--supervise` restarts the daemon. Accepted: plugins are trusted code. |
| E | Plugin runs with the daemon's rights | Same as the daemon (DynamicUser, systemd hardening). Open: run plugins out of process (like the engine) if third-party plugins are ever allowed. |

### 3.5 File formats — TB1 (and TB7 for our own files)

| Format | Parser | Threats | Mitigations |
|---|---|---|---|
| FEN | `Position::from_fen` | malformed fields, impossible positions that crash the move generator (no king, pawns on the back rank) | Validation returns errors; `fuzz_fen` also runs the move generator and checks the hash on every accepted position; FEN→string→FEN round trip. |
| PGN | `read_pgn_games` | huge files, deep variations, unterminated comments/tags, escapes | Iterative tokenizer with explicit errors; `fuzz_pgn` checks write→read round trip. |
| UCI | `parse_info`, `parse_bestmove` | see 3.2 | see 3.2 |
| Daemon protocol | `parse_request`, `LineBuffer` | see 3.3 | see 3.3 |
| Opening book (`book.bin`) | `OpeningBook::open` (mmap) | truncated/forged file, count field larger than the file | Header and size checks before use (track 6 tests cover a truncated book). |
| Storage JSON (track 12) | `json_io` (nlohmann) | deep nesting (stack overflow in recursive parsing), huge numbers, wrong types | nlohmann throws on type errors (caught at the boundary); open: apply `security::nesting_depth` / a size cap before parsing imported files. |
| SQLite database | sqlite3 | a crafted database file | Only our own file, in the user's data directory; accepted. |

### 3.6 chess_server and its protocols — TB5

One TCP port carries three protocols, told apart by the first bytes: the
binary protocol (4-byte big-endian length, then a payload in the binary or
JSON codec), HTTP/1.1 (`GET /api/live`, `/api/games`, `/api/games/<id>`, the
spectator page) and WebSocket upgrades (`/ws/games/<id>`). An optional second
port speaks the same over TLS. `--announce` sends UDP multicast
announcements on the LAN. See `src/net/` and `course/track08.md`.

| | Threat | Mitigation (where) |
|---|---|---|
| S | A man in the middle impersonates the server | TLS contexts come from `security::harden_server_context` / `harden_client_context` (TLS 1.2+, AEAD ciphers only, no compression or renegotiation; `src/net/asio_util.cpp`, track 11). `chess_client` checks the chain **and** the name with `security::expect_peer_host` (SNI + `SSL_set1_host`, IP SANs for addresses). `verify=false` exists for experiments only. |
| S | Stolen or guessed accounts | Passwords hashed with PBKDF2-HMAC-SHA256, 200 000 iterations, 16-byte random salt, constant-time comparison (`net/auth.cpp`). Session tokens are 32 bytes from `RAND_bytes`, expire, and are revoked on logout. Open: login attempt limits per account (the per-connection rate limit slows guessing but a client can reconnect). |
| S | Spoofed LAN announcements send players to a rogue server | Discovery is a convenience; the client still verifies TLS. Accepted on a LAN; off by default. |
| T | Oversized or forged lengths in frames | `FrameDecoder` checks the 4-byte length against `max_frame` (64 KiB) **before** buffering anything and closes the connection (it cannot resynchronise). The binary codec's varints are at most 10 bytes and checked for overflow and truncation; trailing bytes are rejected. Lab 1 shows the bug these checks prevent. |
| T | Deep JSON (stack exhaustion in parsing or in destroying the tree) | `decode_json` refuses nesting deeper than 8 with `security::json_nesting_depth` before nlohmann parses (track 11); frames are ≤ 64 KiB anyway. |
| T | HTTP head abuse (giant heads, header floods, request smuggling) | Head limited in size (413) and to 64 header lines (track 11); only `GET` (405), no request bodies, so no `Content-Length`/`Transfer-Encoding` disagreement to smuggle through; malformed lines are 400s. WebSocket frames: masking rules enforced, control frames ≤ 125 bytes, payload ≤ 64 KiB. |
| T | Cheating: moves out of turn, replayed moves | `GameService` checks the player and the side to move; idempotency keys make retries safe without double moves. |
| T | Hostile numbers on the command line or in queries | `chess_server` parses ports and counts with `security::parse_uint` (whole string, in range; track 11); `/api/games?limit=` is clamped to 1..500. |
| R | Disputed games | Every accepted move is stored with the game (SQLite, outbox events); counters and log lines per connection. Open: request ids in structured logs. |
| I | Eavesdropping | TLS listener (above). The plain port should be bound to loopback (the default) or a private network: the container publishes it on 127.0.0.1 only (`compose.yaml`). |
| I | Secrets in the repository, images or logs | The TLS key is read with `security::read_secret_file` (`--tls-key`; refused if a symlink, readable by group/other, owned by someone else, or inside a git checkout) or `security::load_secret("CHESS_SERVER_TLS_KEY")` (`$NAME` / `$NAME_FILE`, i.e. container secrets). `.gitignore` and `.dockerignore` exclude `secrets/`, `*.key`, `*.pem`. Tokens and password hashes are never logged. Residual: the key is copied into a plain `std::string` for OpenSSL (not wiped). |
| D | Floods, slow clients, idle connections | Token bucket per connection (50/s, burst 100); send queue bounded at 256 messages (slow consumers are dropped); idle, handshake and write timeouts; TCP keepalive; frame and head size limits. Open: a cap on connections per IP and in total (today only the OS file-descriptor limit), and limits on accounts created per address. |
| E | Server compromise → host | Container (`docker/server.Dockerfile`): non-root uid 10001, read-only root filesystem, all capabilities dropped, `no-new-privileges`, pid and memory limits; Docker's default seccomp profile. Built with `CHESSCPP_HARDEN`. The server runs no engine itself; analysis goes to `chess_analyzerd`, whose engine is sandboxed (3.2). |

### 3.7 Build and release — TB6

| | Threat | Mitigation |
|---|---|---|
| S | A fake release | Artifacts signed with cosign (keyless, GitHub OIDC identity); users verify with `cosign verify-blob --certificate-identity …`. |
| T | A dependency or action is swapped (typosquat, compromised tag) | vcpkg `builtin-baseline` pins port versions; Dependabot proposes updates as reviewable PRs; actions should be pinned by commit SHA (Dependabot keeps SHAs current); reproducible builds let anyone rebuild and compare. |
| R | Which source made this binary? | Version + git hash in every binary (`version.hpp`), SBOM (CycloneDX) attached to each release, signed provenance. |
| I | Secrets leak from CI | No long-lived signing keys (keyless); minimal `permissions:` per job. |
| D | n/a | |
| E | Known-vulnerable dependency shipped | Vulnerability scan of the SBOM (grype) and the container image (trivy) in `release.yml`; the release fails on high/critical findings. |

## 4. Hardening already in place

- Compiler/linker: `CHESSCPP_HARDEN=ON` (stack protector, `_FORTIFY_SOURCE=3`,
  `_GLIBCXX_ASSERTIONS`, PIE, full RELRO, noexecstack, CET / CFG on MSVC);
  checked by `tools/check-hardening.sh`.
- systemd unit for the daemon (track 6): `DynamicUser`, `NoNewPrivileges`,
  `ProtectSystem=strict`, `PrivateNetwork`, `RestrictAddressFamilies=AF_UNIX`,
  `RestrictNamespaces`, `MemoryDenyWriteExecute`, `SystemCallFilter=@system-service`
  (see `packaging/systemd/`). Our own seccomp filter for the engine stacks on
  top of systemd's (filters only ever add restrictions). Because of
  `RestrictNamespaces=yes`, keep `SandboxPolicy::new_namespaces` off under
  systemd (the default); add `--sandbox-engine` to `CHESS_ANALYZERD_ARGS` to
  sandbox the engine.
- Containers (`docker/`, `compose.yaml`): multi-stage builds, minimal
  runtime images, non-root user, read-only root filesystem, no capabilities,
  `no-new-privileges`, health checks (`/api/live` for the server, a socket
  `ping` for the daemon).

## 5. Open items (tracked)

1. Landlock / mount namespace for the engine (read-only access to its own files).
2. Windows engine sandbox (AppContainer or restricted token + job object).
3. `SO_PEERCRED` logging in the daemon.
4. Size and depth limits before parsing imported JSON (track 12).
5. Pin GitHub Actions by commit SHA once the workflows settle (track 3).
6. chess_server: per-IP and total connection caps; login attempt limits per account.

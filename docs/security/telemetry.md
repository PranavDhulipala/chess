# Telemetry: design (opt-in, not implemented)

Status: **design only.** ChessCpp sends nothing anywhere. This page says what
telemetry would look like if we add it, so that the first implementation does
not have to invent the privacy rules under deadline pressure. It is part of
track 11 because telemetry is a data flow across a trust boundary (see
[threat-model.md](threat-model.md)) and a release-engineering tool: crash
rates per version tell you whether a release is healthy.

## Principles

1. **Off unless the user turns it on.** No "on by default, opt out in
   settings". The first-run dialog asks once; "No" is the default button.
   Headless programs (`chess_analyzerd`, the CLI tools) only read
   `CHESSCPP_TELEMETRY=1` or a config key; they never prompt.
2. **Nothing personal, nothing about the games.** No positions, moves, PGN,
   file names, paths, user names, host names, IP-derived location, or
   free-form text. If a field could identify a person or reveal what they
   played, it is not collected.
3. **The user can see exactly what is sent.** Every report is first written
   to a local file (`telemetry/pending/*.json`) in the same format that would
   be uploaded; "Show what is sent" in the settings opens that folder.
   `CHESSCPP_TELEMETRY=local` writes the files and uploads nothing.
4. **Small and fixed schema.** A version field and a closed list of keys;
   the uploader drops unknown keys rather than sending them.
5. **Easy to turn off, and off means gone.** Turning it off deletes the
   pending files and the installation id.

## What would be collected

One JSON document per session, at most once a day:

```jsonc
{
  "schema": 1,
  "install_id": "3f1c...e9",          // random 128-bit, made on opt-in, rotated every 90 days
  "version": "0.3.0",
  "build": "release",                 // release | debug | sanitizer
  "os": "windows-10.0",              // family + major.minor only
  "arch": "x86_64",
  "session_minutes": 40,               // rounded to 5
  "features": ["coach", "lessons"],   // which screens were used, from a fixed list
  "engine": "stockfish",              // name only (from "id name"), cut at the first space
  "crashes": 0,                        // crash handler runs since the last report
  "errors": {"engine_restart": 1}     // counters from a fixed list
}
```

Crash reports are separate and need a second, explicit yes per crash ("Send
this report?"), showing the report first. The Linux text report already
contains only the version, the signal, the faulting address and a symbolic
backtrace (`src/security/crash_handler.cpp`). Windows minidumps contain
memory, so they would be symbolised and reduced to a stack on the user's
machine before anything is sent; the raw `.dmp` never leaves it.

## Transport and storage

- HTTPS POST to one fixed endpoint, using `chess_tls`
  (`security::harden_client_context`, TLS 1.2+, certificate and host name
  checked). No third-party SDK: it would bring its own data collection.
- No retries in a loop: if the upload fails, the file stays pending and is
  tried once at the next start; files older than 14 days are deleted
  unsent.
- Server side: keep raw reports 30 days, aggregates (counts per version,
  OS, feature) indefinitely. No IP addresses in logs (the load balancer
  drops them), so the `install_id` is the only join key, and it rotates.

## Threats (STRIDE, the telemetry flow)

| Threat | Example | Mitigation |
|---|---|---|
| Information disclosure | a field leaks a file path or a position | fixed schema, allow-list of keys, local preview, no free text |
| Information disclosure | traffic observed on the network | TLS with host verification |
| Spoofing / tampering | fake reports skew the crash rate | treat counts as hints; rate-limit per install id; never act automatically |
| Denial of service | the endpoint is down and the app hangs | upload on a background thread with a 5 s timeout; never on the UI thread; never blocks exit |
| Repudiation | user says "I never opted in" | the opt-in is stored with its date and the version that asked |

## Implementation plan (when we do it)

1. `src/telemetry/` library: builds the JSON from counters, writes pending
   files; unit-tested with a fake clock and a fake uploader (no network in
   tests).
2. Uploader behind an interface; the real one uses `chess_tls` and is
   compiled only with `CHESSCPP_TELEMETRY_UPLOAD=ON` (default OFF), so a
   distribution can ship a build that cannot upload at all.
3. Settings page and first-run dialog in the Qt app.
4. A privacy note in the README listing every field above.

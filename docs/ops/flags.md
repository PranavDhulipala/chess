# Feature flags

Track 12. Flags are runtime switches. The server reads them every time it
uses one, so a change applies to the next request with no restart.

## Where flags come from

Lowest priority first. A later source overrides an earlier one.

1. The configuration (see `src/ops/config.hpp`). This can be:
   - the `"flags"` object in the `--config` file;
   - `CHESSCPP_FLAGS="a=1,b=true"`;
   - `--flag NAME=VALUE`, which can be repeated.

   These are fixed for the life of the process.
2. The flags file, `--flags-file FILE` (or `CHESSCPP_FLAGS_FILE`). This is a
   flat JSON object.

   A `FlagsWatcher` re-reads the file every `--flags-poll-ms` (default 1 s)
   and applies it when the content changes. If the file does not parse, the
   watcher keeps the last good flags and reports the
   error (chess_server logs it).

   Removing a key from the file brings back the value from the configuration.

```json
{
  "fault.db_latency_ms": 0,
  "protocol.v2": true
}
```

You can check the effective flags with `GET /api/flags`.

## The flags

| Flag | Default | Read by | Effect |
|---|---|---|---|
| `protocol.v2` | `true` | the Hello handshake | `false` caps the protocol version at 1 for new connections. Use it as a kill switch if something in v2 misbehaves. Existing connections keep their version. |
| `tracing` | `true` | each move | `false` stops creating move spans. The log lines still carry the client's trace id. |
| `fault.db_latency_ms` | `0` | every database call | Sleeps this long before each call (capped at 60 s), like a database on a saturated disk. **Drill only.** |
| `fault.db_error_pct` | `0` | every database call | This percentage of calls fail with `Unavailable`. **Drill only.** |
| `fault.engine_crash_loop` | `false` | the engine health probe | The engine dies right after each start. Readiness fails, restarts back off. **Drill only.** |
| `fault.drop_connection_pct` | `0` | each protocol request | This percentage of requests close the connection instead of being answered. Clients reconnect and resume. **Drill only.** |

While any `fault.*` flag fires, the server counts it in
`chess_faults_injected_total{fault=...}`, and the `ChessFaultInjectionActive`
alert tells whoever is on call that a drill is running.

## Rules for flags

- **Read a flag, don't cache it.** `FeatureFlags::enabled()` takes a shared
  lock and reads an immutable snapshot (a `shared_ptr<const Map>`, swapped
  whole on a change), so reading per request is cheap.
- **Every flag has a safe default** that applies when the flag is missing.
  Deleting the flags file must never break the server.
- **Fault flags default to off,** and production configuration never sets
  them. They live in the flags file, so turning one off takes a single edit.
- **Remove flags.** A flag that has been `true` everywhere for a release
  becomes code.
- **Flags are not configuration.** A flag can change at runtime. A
  configuration value cannot. The port, the database, and the thread count
  are configuration.

## Tests

The tests that cover flags:

- `OpsFlags.*` cover typed reads, JSON parsing, the file overriding the
  configuration, reloading at runtime, and keeping the old flags when a file
  is broken.
- `ProtocolEvolution.FlagTurnsV2OffAtRuntime` checks the `protocol.v2` kill
  switch.
- `NetOps.ReadinessFollowsTheChecks` and
  `NetOps.DroppedConnectionFaultIsSurvivedByTheClient` cover the fault flags
  end to end.

# ADR 0004: Chess clocks read an injected `ClockSource`; nothing ticks

- **Status:** accepted (track 7 v2)
- **Context:** Clocks need increments, pause and flag fall. A clock that
  counts down with a timer (subtracting 100 ms per tick) drifts, depends on
  the event loop being responsive, and makes tests sleep for real time.

## Decision

`ChessClock` stores, per side, the time left *as of* the moment the active
side's clock started (`since_`), and computes `remaining()` on demand as
`stored - (now - since_)`. "Now" comes from an injected
`ClockSource`:

- `SteadyClock` (monotonic `std::chrono::steady_clock`) in the app;
- `ManualClock` in tests, moved with `advance(3s)`.

Nothing in the clock runs by itself. The UI's 100 ms `QTimer` only *reads*
the clocks for display and calls `GameController::tick()`, which checks for a
fallen flag. Moves also check the flag first, so a move made after time ran
out is refused even if no tick happened in between.

## Consequences

- No drift: accuracy is that of `steady_clock`, not of the timer.
- Tests are exact and instant ("advance 61 s, tick, Black wins on time").
- A frozen UI shows stale numbers but never miscounts.
- Wall-clock changes (daylight saving, NTP) can't affect a game because the
  source is monotonic.

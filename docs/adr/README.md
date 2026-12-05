# Architecture Decision Records

One file per decision: the context, what was decided, the consequences, and
the alternatives that lost. Number them in order; never rewrite an accepted
ADR, supersede it with a new one.

| # | Decision | Track |
|---|---|---|
| [0001](0001-qt-free-game-controller.md) | Game logic lives in a Qt-free `GameController` | 7 |
| [0002](0002-engine-results-posted-through-executor.md) | Engine results reach the controllers through an injected `Executor` | 7 |
| [0003](0003-command-pattern-for-undo.md) | Undo/redo with the command pattern | 7 |
| [0004](0004-injected-clock-source.md) | Chess clocks read an injected `ClockSource`; nothing ticks | 7 |

API-design decisions (track 12: plugin C ABI, pimpl, semver and deprecation, symbol export policy, protocol versioning) are recorded separately in [`docs/api/`](../api/versioning.md#decision-records) as ADR-0001 to ADR-0005.

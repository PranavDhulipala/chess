# ADR-0005 (API): The protocol evolves by a version negotiated in Hello/Welcome

- **Status:** accepted (track 12; protocol v1 is from track 8)
- **Context:** `chess_server` and its clients (`chess_client`, the app,
  other people's bots) are upgraded independently, so at any moment old
  clients talk to new servers and new clients to old servers. Purely
  additive changes (a field old peers ignore) need no coordination, but some
  changes do: a field that old peers would reject or misread, or a message
  they must not receive. Protocol v1 already starts every connection with
  `Hello{version}` / `Welcome{version}`, and a server answers a version it
  can't speak with `Error{UnsupportedVersion}`.

## Decision

- Additive, ignorable changes keep the version (as in `api-design.md`):
  readers ignore unknown fields.
- Other changes get a new protocol version, **negotiated per connection**:
  the client sends the highest version it speaks; the server replies with
  `Welcome.version = min(client, server)`, and both sides use exactly that
  version for the rest of the connection (what they send and how they
  read).
- A new client that gets `UnsupportedVersion` from an old server reconnects
  with v1 (fallback) instead of failing.
- **Protocol v2** adds `Move.trace_id` (to follow one move through the
  services' logs and traces) and `MovePlayed.san`. They are sent only on a
  connection that negotiated v2. (Implemented with the ops work of track 12
  part 2, in `src/net`.)
- Dropping support for an old version is a MAJOR server release, announced
  one MINOR ahead, like any deprecation (ADR-0003).

## Consequences

- Every combination of old/new client and server works: v1–v1, v1–v2 (the
  new side speaks v1), v2–v2. Tests cover each pair.
- Each side carries code for every version it still supports; supporting
  few versions at a time keeps that small.
- Behaviour is decided once per connection, not per message: easy to
  reason about, easy to log ("negotiated v2").
- The version is per connection, so a reconnect after an upgrade picks up
  the new version naturally (session resume, track 8).

## Alternatives considered

- **Feature flags / capability lists** in Hello (`["trace_id", "san"]`):
  finer-grained, good when features are independent and optional; more
  combinations to test. A version number is enough for now; capabilities can
  be added later as a v1-compatible field.
- **A new endpoint or port per version** (`/v2/...`): common for REST,
  heavy for a long-lived socket protocol, and doubles the listeners.
- **Only ever additive changes**: works until the first change that is not
  (Protobuf `required` fields taught everyone this); negotiation costs one
  field that already exists.

# Track 8 · Networking: an online chess server

**You will build** `chess_server`, a server that many people can play on at
once, and `chess_client`, a command-line client. They use TCP with your own
framing and binary protocol, accounts and sessions, TLS, retries that never
play a move twice, a REST API and live WebSocket spectating on the same port,
LAN discovery over UDP, and (on Linux) a gRPC analysis service backed by
Stockfish.

**You will learn**:

- TCP as a byte stream: framing, partial reads and writes.
- Protocol design and versioning: a binary codec compared with JSON and Protobuf.
- Asio coroutines, with timeouts, strands and backpressure.
- Password hashing and session tokens.
- TLS and certificate verification.
- Idempotency and exponential backoff.
- HTTP/1.1 and WebSocket from the RFCs.
- UDP broadcast and multicast, and DNS failure modes.
- gRPC deadlines and cancellation.

```text
python tools/make_exercise.py --track 8 --out ../track8
```

Needs Asio, OpenSSL, nlohmann-json and SQLite. With vcpkg on Windows:
`asio openssl nlohmann-json sqlite3`. On Ubuntu: `libasio-dev libssl-dev
nlohmann-json3-dev libsqlite3-dev`. For the Protobuf and gRPC parts, Ubuntu
also needs `libprotobuf-dev protobuf-compiler libgrpc++-dev
protobuf-compiler-grpc`. Without them those parts are skipped.

## Background

- **TCP is a byte stream, not a message stream.** One `send` of 100 bytes
  can arrive as one `recv` of 100 bytes, or as 3 + 97, or merged with the
  next message. Every protocol on TCP needs framing. Ours puts a 4-byte
  big-endian length before each payload and enforces a maximum, so a hostile
  length can't make us allocate 4 GiB. A decoder that works when the frame
  arrives one byte at a time works always.
- **The wire format is an API.** Our binary codec is compact and strict, and
  it versions the whole payload. JSON is readable and self-describing, so
  browsers use it. Protobuf tags every field, which lets old readers skip new
  fields: that tagging is what buys schema evolution. The tests print the
  sizes of all three. Decoders treat input as hostile: every length is
  checked against the bytes actually left.
- **One port, many protocols.** HTTP requests start with a letter
  (`GET /…`). Our frames start with a length byte that is 0 for any sane
  frame. The server sniffs the first byte and serves REST,
  WebSocket-upgrade, or the game protocol on one listening socket.
- **Coroutines and strands.** Each connection runs a reader coroutine and a
  writer coroutine, joined with `&&`, on its own strand. The writer drains a
  bounded queue. If the queue is full, the client isn't reading, and we
  disconnect it. That rule is backpressure: without it, one slow client
  grows the server's memory without limit. Every read has a timeout, built
  by racing it against a timer with `||`.
- **Passwords**: never stored, only `PBKDF2-SHA256(password, salt,
  200 000 iterations)`. A random salt per user defeats precomputed tables.
  Iterations make each guess expensive, so we run hashing off the I/O
  threads. Compare in constant time, and give the same error for "no such
  user" and "wrong password".
- **TLS** gives confidentiality and integrity, and authenticates the server
  *only if the client verifies the certificate*. Verification has two
  parts: the chain must lead to a CA we trust, and the name must match the
  host we meant (`host_name_verification`, plus SNI). A man in the middle
  can present a valid certificate for *his* name. The name check is what
  stops him.
- **Retries need idempotency.** A dropped connection after you sent a move
  leaves you not knowing whether it was played. If you retry with the same
  idempotency key, the server answers "already played" (`duplicate=true`)
  and doesn't play it twice. Retries wait with exponential backoff and
  jitter, so a thousand clients don't reconnect in lockstep after a restart.
- **UDP** has no connection, ordering or delivery guarantee, and it can
  duplicate datagrams. Discovery announcements carry an instance id and a
  sequence number. The listener ignores duplicates and stale datagrams, and
  forgets servers that go quiet.

## Steps

Do them in order. Run `ctest -L track8` (or `net_tests --gtest_filter=Net…`)
after each step.

1. **Framing** (`src/net/frame.cpp`): `FrameDecoder::next`. Tests:
   `NetFrame.*`, including the byte-at-a-time test.
2. **Binary codec** (`src/net/codec_binary.cpp`): `BinaryReader::read_varint`
   (LEB128, at most 10 bytes), then `decode_binary`. Encoding is given; read
   it first. Tests: `NetVarint.*`, `NetCodec.*`, including the fuzz tests.
   Compare `codec_json.cpp`: it is the same generic walk over `fields()`.
3. **Passwords** (`src/net/auth.cpp`): `hash_password` and the constant-time
   compare in `verify_password`. Tests: `NetAuth.*`.
4. **Rate limit and backoff** (`src/net/resilience.hpp`):
   `TokenBucket::try_take` and `Backoff::next`. Both take the time as a
   parameter, so the tests need no sleeping. Tests: `NetRateLimit.*`,
   `NetBackoff.*`.
5. **The rules of play** (`src/net/game_service.cpp`):
   `GameService::apply_move`. The order of the checks is the lesson. Why
   must the idempotency-key lookup come *before* the turn check? Tests:
   `GameServiceTest.*`.
6. **Timeouts** (`src/net/asio_util.hpp`): `read_with_timeout`. Race the
   read against a timer with `||`. Tests: `NetServer.IdleConnectionsTimeOut`.
7. **Backpressure** (`src/net/server.cpp`): `Connection::enqueue`. Tests:
   `NetServer.SlowConsumerIsDisconnected`. After this step, all `NetServer.*`
   and `NetTls.*` tests should pass. Read `serve_binary`, `dispatch` and
   `write_loop` to see the whole connection.
8. **Reconnect** (`src/net/client.cpp`): `ChessClient::Impl::run`. Connect
   with retries and backoff, but not when the error is `permanent`. A
   rejected certificate will be rejected again. Tests: `NetClientConnect.*`,
   `NetServer.Reconnect…`, `NetServer.MoveRetries…`.
9. **WebSocket** (`src/net/http.cpp`): `websocket_accept` (RFC 6455
   §4.2.2), then `WsDecoder::next` (§5.2). Tests: `NetWebSocket.*`,
   `NetWebSocketServer.*`.
10. **Discovery** (`src/net/discovery.cpp`): `DiscoveryTable::on_announcement`.
    Tests: `NetDiscovery.*`, `NetDiscoveryUdp.*`.
11. **gRPC** (Linux, `src/net/grpc_analysis.cpp`): `AnalysisService::Analyze`.
    Tests: `NetGrpc.*`, and `NetGrpcStockfish.*` with `CHESSCPP_STOCKFISH` set.

Then play. In three terminals:

```text
chess_server --db games.db --announce
chess_client register alice pw ; chess_client play alice pw bob
chess_client register bob pw   ; chess_client play bob pw alice
```

Watch from a browser: `http://localhost:7878/api/live`, then
`/api/games/<id>`. Spectate with `chess_client spectate <game>`.

## Definition of done

- `ctest -L track8` passes on Windows and Linux, warning-free. On Linux the
  gRPC tests run too.
- Two `chess_client`s play a full game through `chess_server`. Kill one
  client's network mid-game, for example by stopping and restarting the
  server: it reconnects and resumes, and no move is played twice.
- `chess_client --tls-ca wrong.pem` refuses to connect.

## Labs

Run them on Linux (WSL is fine). The guide is
[`docs/labs/track08.md`](../docs/labs/track08.md). Write your results there.

1. **TCP lifecycle.** Watch a connection go through `LISTEN`, `ESTABLISHED`,
   `FIN-WAIT`, `TIME-WAIT` with `ss -tanp`. Which side ends up in TIME_WAIT,
   and why does it last 60 s on Linux? Why does `SO_REUSEADDR` let the
   server restart immediately?
2. **The handshake on the wire.** Capture the three-way handshake with
   `tcpdump -i lo port 7878`, or with `strace -e trace=network` if you can't
   use sudo. Find SYN, SYN-ACK and ACK, and then the TLS ClientHello.
3. **Nagle.** Run `labs/track08/nagle.cpp` (`lab_nagle`). It measures
   request/response latency for small writes, with and without
   `TCP_NODELAY`. Explain the about-40 ms stalls: Nagle's algorithm and
   delayed ACK interact. Why does the server set `TCP_NODELAY`, and when
   would you *not* set it?
4. **Man in the middle.** Start the server with a self-signed certificate
   and connect with `--tls-ca` set to a different CA. Read the error. Then
   connect with the right CA but the wrong `--tls-name`. Which check failed
   each time?
5. **"Works on my machine."** Start the server with `--bind 127.0.0.1` and
   connect from another machine (or from Windows to WSL). Diagnose it with
   `ss -tlnp`: which address is it listening on? Fix it with `--bind
   0.0.0.0`. Then name the next two things that can block you: the host
   firewall, and NAT or port forwarding.

## Interview questions this track answers

- How do you send messages over TCP? What does `recv` actually guarantee?
- What happens when a client stops reading? How do you protect the server?
- How should passwords be stored? Why a salt, and why slow?
- What does TLS protect against, and what does certificate verification add?
- A request timed out. Did it happen? How do you make retries safe?
- Why exponential backoff with jitter?
- What is TIME_WAIT for? What is Nagle's algorithm?
- How does a WebSocket start from HTTP? Why are client frames masked?
- TCP or UDP for service discovery? How do you cope with loss and duplicates?
- What does a gRPC deadline do on the server side?

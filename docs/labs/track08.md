# Track 8 lab notes: networking

This is the reference write-up for the track 8 labs. In your starter copy,
your own notes replace this file.

All output below is real. It was captured on WSL 2 (Ubuntu 24.04, kernel
TCP over loopback) from the `linux-gcc` build. The programs are in
`build/linux-gcc/src/net/`. The server ran as:

```text
chess_server --bind 127.0.0.1 --port 17878 --db lab.db --quiet
```

## 1. TCP lifecycle and TIME_WAIT

Start the server, open a connection (bash's `/dev/tcp` is enough), close it,
then make an HTTP request with `chess_client history`. Look at `ss` after
each step.

```text
--- listening
State  Recv-Q Send-Q Local Address:Port  Peer Address:PortProcess
LISTEN 0      4096       127.0.0.1:17878      0.0.0.0:*    users:(("chess_server",pid=33807,fd=10))
--- established (both ends)
LISTEN 0      4096       127.0.0.1:17878      0.0.0.0:*     users:(("chess_server",pid=33807,fd=10))
ESTAB  0      0          127.0.0.1:58882    127.0.0.1:17878 users:(("ss",pid=33814,fd=3),("bash",pid=33801,fd=3))
ESTAB  0      0          127.0.0.1:17878    127.0.0.1:58882 users:(("chess_server",pid=33807,fd=11))
--- after the client closed
LISTEN    0      4096       127.0.0.1:17878      0.0.0.0:*
TIME-WAIT 0      0          127.0.0.1:58882    127.0.0.1:17878
--- a REST request, then the sockets left behind
HTTP 200
[]
LISTEN    0      4096       127.0.0.1:17878      0.0.0.0:*
TIME-WAIT 0      0          127.0.0.1:17878    127.0.0.1:58886
TIME-WAIT 0      0          127.0.0.1:58882    127.0.0.1:17878
$ ss -tano state time-wait
0      0          127.0.0.1:17878    127.0.0.1:58886 timer:(timewait,59sec,0)
0      0          127.0.0.1:58882    127.0.0.1:17878 timer:(timewait,59sec,0)
```

What this shows:

- **Loopback shows both ends.** The listening socket (backlog 4096, from
  `SOMAXCONN`) and the two `ESTAB` sockets of one connection, one per side.
- **TIME_WAIT belongs to whoever closes first.** In the first case the
  client closed first, so the client's port 58882 waits. In the REST case
  the *server* closes, because the client asked for `Connection: close`. So
  the server's side `17878 → 58886` waits. A busy HTTP/1.0-style server
  piles up thousands of these. That is one reason for keep-alive: the server
  supports it, and `NetHttpServer.KeepAliveServesSeveralRequestsOnOneConnection`
  tests it.
- **Why it lasts 60 s.** TIME_WAIT lasts 2×MSL; Linux hard-codes it as
  `TCP_TIMEWAIT_LEN`, 60 s. `timer:(timewait,59sec)` is that timer. It does
  two jobs. It lets a lost final ACK be re-sent when the peer retransmits its
  FIN. And it stops a delayed segment of the old connection from being
  accepted into a new connection with the same four-tuple.
  `tcp_fin_timeout` (also 60) is a different timer: it governs FIN_WAIT_2.
- **Restarting the server.** Asio's acceptor sets `SO_REUSEADDR` by
  default, so `bind` succeeds while old connections to the port sit in
  TIME_WAIT. Without it, a restarted server fails with "address already in
  use" for up to a minute.

## 2. The handshake on the wire

`tcpdump` is not installed in this WSL image, and installing it needs sudo.
With it, you would run:

```text
sudo tcpdump -i lo -n 'tcp port 17878'
IP 127.0.0.1.58882 > 127.0.0.1.17878: Flags [S],  seq 123, win 65495, options [mss 65495,sackOK,TS,nop,wscale 7]
IP 127.0.0.1.17878 > 127.0.0.1.58882: Flags [S.], seq 456, ack 124, ...
IP 127.0.0.1.58882 > 127.0.0.1.17878: Flags [.],  ack 457
...                                    Flags [P.]  (data)    then [F.] / [.] for the close
```

That is SYN, SYN-ACK, ACK, then data with PSH, then FIN and ACK from each
side. The TLS port would show a `ClientHello` as the first data segment.
`tcpdump -X` shows the SNI name in clear text: TLS 1.3 still sends it
unencrypted.

Without root, `strace` shows the same lifecycle from the program's side:

```text
$ strace -f -e trace=socket,connect,setsockopt,sendto,recvfrom chess_client --port 17878 history 1
socket(AF_INET, SOCK_STREAM, IPPROTO_TCP) = 6
connect(6, {sa_family=AF_INET, sin_port=htons(17878), sin_addr=inet_addr("127.0.0.1")}, 16) = -1 EINPROGRESS (Operation now in progress)
setsockopt(6, SOL_TCP, TCP_NODELAY, [1], 4) = 0
setsockopt(6, SOL_SOCKET, SO_KEEPALIVE, [1], 4) = 0
setsockopt(6, SOL_TCP, TCP_KEEPIDLE, [30], 4) = 0
setsockopt(6, SOL_TCP, TCP_KEEPINTVL, [10], 4) = 0
setsockopt(6, SOL_TCP, TCP_KEEPCNT, [3], 4) = 0
sendto(6, "GET /api/games?limit=1 HTTP/1.1\r"..., 103, MSG_NOSIGNAL, NULL, 0) = 103
recvfrom(6, "HTTP/1.1 200 OK\r\nContent-Type: a"..., 4096, 0, NULL, NULL) = 113
recvfrom(6, "", 4096, 0, NULL, NULL) = 0
```

- `connect` returns `EINPROGRESS`. Asio's sockets are non-blocking, so the
  handshake completes in the background and epoll reports it. The connect
  timeout is a timer racing that event.
- Next come the socket options from `tune_socket`. Keepalive probes after
  30 s idle, every 10 s, and gives up after 3. A peer that vanished, such as
  a pulled cable or a NAT that forgot us, is then detected in about a
  minute instead of the kernel default of more than two hours. The game
  protocol's own heartbeat (a `Ping` every 15 s) catches it sooner, and also
  catches a peer whose kernel is alive but whose process is stuck.
- `MSG_NOSIGNAL`: writing to a closed socket returns `EPIPE` instead of
  killing the process with `SIGPIPE`.
- `recvfrom` returning 0 is end-of-stream: the server closed.

## 3. Nagle's algorithm and delayed ACK

`lab_nagle` (`labs/track08/nagle.cpp`) times 50 request/response rounds of
8 bytes. Each request goes out either as two 4-byte writes (header, then
body) or as one write.

```text
$ lab_nagle 50
client                              median (us)     max (us) total (ms)
Nagle on,  two writes                     44000        44156     2155.5
TCP_NODELAY, two writes                     136        13962       20.7
Nagle on,  one write                        125          224        6.4
```

Each round costs 44 ms with Nagle on. The steps are:

1. The client sends the header. Nothing is in flight, so it goes at once.
2. The client writes the body. Nagle holds back a small segment while
   earlier data is unacknowledged, so the body waits for the ACK of the
   header.
3. The server has the header but can't reply without the body. Its TCP
   *delays the ACK* and hopes to piggyback it on a reply. The delayed-ACK
   timer is about 40 ms on Linux.
4. The timer fires, the ACK goes out, the body is released, and the reply
   follows. That is one 40 ms stall per request.

There are two fixes, and the table shows both:

- `TCP_NODELAY` turns Nagle off. It cuts the time about 100×.
- Writing the whole message at once is better still: one segment, one
  syscall. This is why `chess_server` and `ChessClient` encode a whole frame
  (length prefix and payload) into one buffer before writing, and also set
  `TCP_NODELAY`. A chess move is small and latency-sensitive: nobody wants
  40 ms added to a blitz move.

Keep Nagle on, which is the default, for bulk streams that are written in
small pieces, like a chatty logger or `telnet` keystrokes over a slow link.
There it saves many tiny packets. With `TCP_NODELAY`, every `write` can
become a packet. Turning off Nagle makes your own write batching matter.

## 4. TLS: what a man in the middle sees

The certificates were made with `openssl req` and `openssl x509`:

- A lab CA.
- A server certificate signed by the CA, with SAN `DNS:localhost` and
  `IP:127.0.0.1`.
- An *impostor*: a self-signed certificate for the same names, with its
  own key.

The server listened for TLS on 17879.

```text
--- right CA, right name
$ chess_client --host localhost --port 17879 --tls-ca ca.pem register lab password1
registered lab
--- the client trusts the wrong CA (the impostor's certificate)
$ chess_client --host localhost --port 17879 --tls-ca evil.pem register lab password1
error (connect): TLS handshake failed: certificate verify failed (SSL routines)
--- right CA, wrong name
$ chess_client --host 127.0.0.1 --port 17879 --tls-ca ca.pem --tls-name chess.example.com register lab password1
error (connect): TLS handshake failed: certificate verify failed (SSL routines)
bye: 3 connections, ...
--- the server is the impostor; the client trusts the real CA
$ chess_client --host localhost --port 17879 --tls-ca ca.pem register lab password1
error (connect): TLS handshake failed: certificate verify failed (SSL routines)
$ openssl s_client -connect 127.0.0.1:17879 -CAfile ca.pem -verify_hostname localhost
verify error:num=18:self-signed certificate
Verify return code: 18 (self-signed certificate)
```

- **The MITM case is the last one.** The attacker controls the network and
  answers with his own certificate. He can make one for `localhost`, but he
  can't make our CA sign it. The chain check fails ("self-signed
  certificate"), so the client never sends the password.
- **The wrong-name case is the other half.** The certificate is genuine
  and signed by our CA, but it is for `localhost`, not `chess.example.com`.
  Without `host_name_verification`, any certificate from any trusted CA
  would be accepted for any host. An attacker who has a real certificate
  for *his own* domain could then impersonate ours. Chain plus name is the
  whole check. The tests cover all of these cases (`NetTls.*`). The test
  certificates are generated in memory at test time, so no key is
  committed.
- **No retries.** The server counted 3 connections for the three attempts.
  A certificate error is `permanent` in `ClientError`, so the client does
  not retry it with backoff. Retries are for transient failures; a rejected
  certificate will be rejected again. An earlier version retried 5 times
  and the server counted 11 connections.

## 5. "It works locally but not from another machine"

```text
$ chess_server --bind 127.0.0.1 --port 17878 ...
$ ss -tlnp 'sport = :17878'
LISTEN 0      4096       127.0.0.1:17878      0.0.0.0:*    users:(("chess_server",...))
$ bash -c 'exec 3<>/dev/tcp/172.18.101.159/17878'     # this machine's eth0 address
bash: connect: Connection refused

$ chess_server --bind 0.0.0.0 --port 17878 ...
LISTEN 0      4096         0.0.0.0:17878      0.0.0.0:*    users:(("chess_server",...))
connected via 172.18.101.159
```

`ss -tlnp` answers the first question: which address is the socket bound
to? `127.0.0.1` accepts only connections addressed to loopback. Even
connections from the same machine fail when they go through its eth0
address. That is the symptom "works on my machine". Bind `0.0.0.0` (or
`::`, or one specific interface address) to accept from the network. The
server's default is `127.0.0.1` on purpose: exposing a service to the
network should be a decision you make, not an accident.

Diagnose in this order:

1. Is it listening, and on which address? Use `ss -tlnp`, or
   `netstat -ano` on Windows.
2. Can you reach it locally through the external address? This rules out
   the bind address.
3. **Host firewall.** Check `sudo ufw status` or `nft list ruleset` on
   Linux, and Windows Defender Firewall on Windows. A blocked port times
   out, because the SYN is dropped. A refused port answers at once with an
   RST. The difference tells you which case you are in.
4. **The path.** NAT or port forwarding, or cloud security groups. WSL 2 is
   itself behind a NAT: from another PC you reach a WSL server only through
   a Windows port proxy, such as `netsh interface portproxy`, or with WSL's
   mirrored networking mode.

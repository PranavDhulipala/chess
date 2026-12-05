# Track 6 · Linux systems: chess_analyzerd

**You will build** `chess_analyzerd`, a Linux daemon that serves chess
analysis over a Unix domain socket:

```text
$ chess_analyze analyze movetime=200 rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1
ok bestmove e2e4 | 1 +0.37 d13 e2e4 e7e5
$ chess_analyze book  <fen>        ->  ok book e2e4 16 d2d4 10 c2c4 2 g1f3 2
$ chess_analyze eval  <fen>        ->  ok eval center +0 material +0 total +0
```

The daemon has these parts:

- **A single-threaded event loop.** It is built on epoll and drives every
  client, signal and timer.
- **Engine searches** run on the engine client from track 4.
- **An mmap'ed opening book.**
- **Evaluation plugins** loaded with `dlopen` behind a versioned C ABI.
- **systemd integration**: units, socket activation, readiness notification
  and journald logging.
- **A supervisor mode** that restarts a crashed worker.
- **A Debian package** with an FHS install layout.

**You will learn**:

- **I/O and events:** non-blocking I/O; edge- vs level-triggered epoll; and
  `signalfd`, `timerfd` and `eventfd`, which turn signals, timers and
  cross-thread wakeups into file descriptors.
- **Daemon life cycle:** graceful shutdown with a drain, and resource limits.
- **The process model:** `fork`/`exec`, async-signal-safety, pidfds and
  reaping.
- **Descriptor discipline:** `O_CLOEXEC` everywhere.
- **Introspection:** reading `/proc`.
- **Libraries and ABIs:** `mmap`, and `dlopen`/`dlsym` with ABI versioning.
- **systemd's wire protocols**, written by hand: `sd_listen_fds` and
  `sd_notify`.
- **The tools** strace, ltrace, gdb, valgrind and ldd. perf, namespaces and
  cgroups are covered as overviews.

This track is **Linux only**. On Windows the `src/daemon` folder is skipped
by CMake. Use WSL (Ubuntu 24.04) and the `linux-gcc` presets:

```text
python tools/make_exercise.py --track 6 --out ../track6
cd ../track6
cmake --preset linux-gcc && cmake --build --preset linux-gcc
ctest --preset linux-gcc -L track6
```

Packages, from `tools/setup-ubuntu.sh` or `apt`: `build-essential cmake
ninja-build`, plus `stockfish strace ltrace gdb valgrind` for the labs.

## Background

- **One thread, many clients.** A blocking server needs a thread per
  client. An *event loop* instead asks the kernel "which of these fds are
  ready?" (`epoll_wait`) and does only non-blocking work on the ready ones.
  Everything is an fd here, so one `epoll_wait` covers all of it:
  - the listening socket and the clients,
  - signals (`signalfd`),
  - the housekeeping timer (`timerfd`),
  - wakeups from the engine thread (`eventfd`).
- **Level vs edge triggered.** Level-triggered (the default) means "tell me
  *while* there is data". Edge-triggered (`EPOLLET`) means "tell me when
  *new* data arrives". With edge-triggered you must read until `EAGAIN`, or
  the rest of the data waits forever. The test
  `EventLoop.LevelTriggeredRepeatsEdgeTriggeredDoesNot` shows the
  difference. The server supports both (`--level-triggered`), and every
  server test runs in both modes.
- **Signals are hard; signalfd makes them easy.** A signal handler may only
  call async-signal-safe functions, so not `malloc`, not `printf`, and no
  locks. If you block `SIGTERM`/`SIGINT`/`SIGHUP` with `pthread_sigmask`
  *before any thread starts*, they stay pending, and a `signalfd` lets the
  loop `read()` them like data.
- **Close-on-exec.** Every fd a process holds is inherited by any program
  it `exec`s, unless the fd is marked `FD_CLOEXEC`. A leaked listening
  socket keeps the port busy after you exit; a leaked pipe end means the
  reader never sees EOF (see track 4). Pass `*_CLOEXEC` *at creation*:
  `SOCK_CLOEXEC`, `O_CLOEXEC`, `EPOLL_CLOEXEC`. A later `fcntl` races with
  `fork` in other threads.
- **fork, then exec.** After `fork` in a multi-threaded program, the child
  has one thread and a copy of locks that other threads may have held. Until
  `execve`, it may only call async-signal-safe functions. Prepare
  everything (argv, envp, the resolved path) *before* `fork`.
- **pidfds** (Linux 5.3+) are file descriptors for processes. They cannot
  be confused with a recycled PID, they become readable when the process
  exits (so they work with epoll), and you can `waitid(P_PIDFD)` and
  `pidfd_send_signal` with them.
- **systemd's protocols are tiny.**
  - **Socket activation:** systemd creates the listening socket and starts
    you with it as fd 3, plus `LISTEN_PID` and `LISTEN_FDS` in the
    environment. Clients can connect before you start, and while you
    restart.
  - **Readiness:** with `Type=notify`, you send `READY=1` as one datagram
    to `$NOTIFY_SOCKET`.
  - **Logging:** stdout and stderr go to journald. A `<N>` prefix sets the
    priority.
- **mmap** maps a file into memory. The page cache *is* the data: no
  `read()` and no copy, and several processes share one copy. Once mapped,
  the fd can be closed.
- **A plugin ABI is a C ABI.** C++ name mangling, exceptions and the
  standard library's layout are not stable across compilers. Plugins
  therefore export one `extern "C"` function that returns a plain struct of
  function pointers. Versioning works in two ways:
  - **Compatible additions:** the major version stays the same, and the
    struct may grow at the end. `struct_size` tells the host which fields
    exist.
  - **Incompatible changes:** a new symbol, `chess_plugin_entry_v2`.

## The pieces

| File | What it does |
|---|---|
| `src/daemon/fd.hpp` | `UniqueFd` (RAII for fds), errno helpers |
| `src/daemon/event_loop.*` | epoll loop; signalfd, timerfd, eventfd helpers |
| `src/daemon/protocol.*` | the line protocol: `LineBuffer`, `parse_request`, socket paths |
| `src/daemon/server.*` | the analysis server on top of the loop |
| `src/daemon/opening_book.*` | the mmap'ed book: file format, writer, lookup |
| `src/daemon/plugin_abi.h` | the C ABI plugins implement |
| `src/daemon/plugin_host.*`, `plugin_engine.*` | loading plugins; a plugin-only fallback engine |
| `src/daemon/systemd.*` | `LISTEN_FDS` and `sd_notify`, by hand |
| `src/daemon/subprocess.*` | `fork`/`exec`, pidfds, reaping |
| `src/daemon/proc.*` | `/proc` readers, rlimits |
| `src/daemon/supervisor.*` | `--supervise`: restart a crashed worker with backoff |
| `apps/analyzerd_main.cpp`, `apps/analyze_cli.cpp` | the daemon and the client |
| `plugins/*.c` | two plugins, in C |
| `packaging/`, `cmake/packaging.cmake` | systemd units, maintainer scripts, CPack |

The protocol is one request per line and one reply line per request, in
order: `ping`, `stats`, `quit`, `book <fen>`, `eval <fen>`,
`annotate <move> <fen>` and `analyze [movetime=N] [multipv=N] <fen>`.
Replies start with `ok` or `err`. You can try it with `socat - UNIX-CONNECT:<path>`.

## Steps

Do them in order. After each step, build and run
`ctest --preset linux-gcc -L track6` (or `daemon_tests --gtest_filter=Book.*`
and similar) and watch more tests pass. Before you start, 51 of the 59 tests
fail.

**Part A: the event loop**

1. **`make_signalfd`** (`event_loop.cpp`): block the signals with
   `pthread_sigmask`, then `signalfd(-1, &set, SFD_NONBLOCK | SFD_CLOEXEC)`.
   Why must this run before any other thread exists? Tests:
   `EventLoop.Signalfd*`.
2. **`EventLoop::run_once`**: call `epoll_wait`, retrying on `EINTR`. For
   each event, unpack `fd` and `generation` from `data.u64`. Skip the event
   if the fd is no longer registered *or* has a newer generation (a handler
   earlier in the same batch may have closed it, and `accept` may have
   reused the number). Then call the handler. Tests: `EventLoop.*`.

**Part B: the mmap'ed book and plugins**

3. **`OpeningBook::open`** (`opening_book.cpp`): `open(O_RDONLY | O_CLOEXEC)`,
   `fstat`, `mmap(PROT_READ, MAP_PRIVATE)`, close the fd. Then validate the
   header (magic, version, entry size, and that `count` entries fit in the
   file). A truncated or foreign file must be an error, not a crash.
4. **`OpeningBook::lookup`**: the entries are sorted by key, so use
   `std::equal_range` over the mapped array. Tests: `Book.*`.
5. **`PluginHost::load`** (`plugin_host.cpp`): `dlopen(RTLD_NOW | RTLD_LOCAL)`,
   then `dlsym(CHESS_PLUGIN_ENTRY_SYMBOL)` (clear `dlerror()` first). Call
   the entry point and check `abi_major`, `struct_size`, `name` and
   `evaluate`. Keep the handle in a `unique_ptr` with `dlclose` as its
   deleter. Tests: `Plugins.*`, including the two deliberately bad plugins
   in `tests/plugins/`.

**Part C: systemd and processes**

6. **`take_listen_fds`** (`systemd.cpp`): accept the fds only if
   `LISTEN_PID` is *our* pid, because the variables may have been inherited
   from a parent. Unset the variables so that our own children don't take
   the fds too, and set `FD_CLOEXEC` on fds `3 .. 3+n-1`.
7. **`notify`**: build a `sockaddr_un` from `$NOTIFY_SOCKET`. A leading `@`
   means the abstract namespace: replace it with a NUL byte, and pass the
   exact address length. Send one datagram. Tests: `Systemd.*`.
8. **`spawn`** (`subprocess.cpp`): this is the biggest step.
   - **In the parent:** resolve the path and build `argv`/`envp` *before*
     forking. Create a `pipe2(O_CLOEXEC)` for exec errors.
   - **In the child**, using only async-signal-safe calls:
     - Move `pass_fds` to 3, 4, … (dup them above the target range first so
       they can't overwrite each other).
     - `close_range(..., CLOSE_RANGE_CLOEXEC)` the rest.
     - Clear the signal mask, and set SIGPIPE back to `SIG_DFL`.
     - Fill in `LISTEN_PID` with your own digits (no `snprintf`).
     - `execve`. If it fails, write `errno` to the pipe and call `_exit(127)`.
   - **Back in the parent:** a read of 0 bytes on the pipe means the exec
     succeeded. Finish with `pidfd_open`.
9. **`reap`**: `waitid(P_PIDFD, fd, &info, WEXITED | WNOHANG?)`. Return the
   exit code, or 128 + the signal number if the child was killed (the shell
   convention). Tests: `Process.*`.
10. **`list_fds`** (`proc.cpp`): for each entry of `/proc/<pid>/fd`, call
    `readlink` and parse the octal `flags:` line in `/proc/<pid>/fdinfo/<n>`
    to find out whether `O_CLOEXEC` (`02000000`) is set. Tests: `Proc.*`.
    The daemon test `EveryDescriptorItOpensIsCloseOnExec` uses this on the
    real daemon *and* on its Stockfish child.

**Part D: the server**

11. **`Server::open_listener`** (`server.cpp`): create a
    `socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC)`. If the
    path exists, delete it only if it *is* a socket and nobody answers a
    `connect`. Otherwise refuse to start, so that a second daemon cannot
    steal a running daemon's socket. Then `bind` and `listen`.
12. **`on_accept`**: call `accept4(..., SOCK_NONBLOCK | SOCK_CLOEXEC)` until
    `EAGAIN`. When there are too many clients, or the server is draining,
    write `err server busy` and close. On `EMFILE`, use the spare-fd trick: close
    the reserved `/dev/null` fd, accept and close the client, then reopen
    the spare. Otherwise the listener stays readable forever and the loop
    spins.
13. **`read_client`**: read into the client's `LineBuffer` and handle every
    complete line.
    - Edge-triggered: loop until `EAGAIN`. Level-triggered: read once.
    - `read() == 0` is a half-close: stop reading, but still answer what
      was asked.
    - A line longer than `max_line` gets `err request longer than N bytes`, and the
      connection is closed.
14. **`flush`**: call `send(..., MSG_NOSIGNAL)` until the buffer is empty or
    `EAGAIN`. Watch for `EPOLLOUT` only while output is pending. Drop a
    client whose backlog exceeds `max_output`: a client that never reads
    must not grow our memory. Close once a half-closed client has nothing
    left in flight. Tests: `ServerTest/*` (Edge and Level).
15. **`begin_shutdown`**: send systemd `STOPPING=1`, close the listener and
    unlink *our* socket (not an inherited one), stop reading requests,
    finish the analyses in flight, and arm a drain deadline. Tests:
    `Server.ShutdownWaitsForAnalysesInFlight` and the `Daemon.*` end-to-end
    tests.

When everything passes, run the real thing:

```text
build/linux-gcc/stage/bin/chess_analyzerd --engine /usr/games/stockfish --debug
build/linux-gcc/stage/bin/chess_analyze ping stats "book <fen>"
```

The build creates a `stage/` tree with the same layout as the installed
package. The daemon finds its plugins and book relative to
`/proc/self/exe`, so the same binary works from the build tree, from `/usr`,
and from an unpacked `.deb`.

## Definition of done

- `ctest --preset linux-gcc -L track6` passes, including the Stockfish
  test (`Daemon.SurvivesKill9OfItsEngine`). Run it a few times
  (`--repeat until-fail:10`): these tests use real sockets and processes,
  and a flaky test is a bug.
- `valgrind --leak-check=full --track-fds=yes` on the daemon shows no
  errors, no leaks and no fd of ours left open at exit.
- `strace -f` of a session shows `*_CLOEXEC` on every fd the daemon
  creates, and `EAGAIN` ending each edge-triggered drain.
- `cpack` builds `chesscpp_*.deb`. The daemon runs from `dpkg -x` output,
  and under the user units of lab 4 below.

## Labs

Write up each lab in `docs/labs/track06.md`, with real output. The
reference write-up is there; do your own first.

1. **strace.** Trace startup, one request and SIGTERM (`strace -f -tt`).
   Find every fd creation and check its CLOEXEC flag. Explain the `EAGAIN`
   errors in `strace -c`. Then run the daemon with `--level-triggered` and
   compare the syscall counts. Why does `strace -p` fail on Ubuntu?
2. **ltrace and the loader.** Watch `dlopen`/`dlsym` with ltrace, list a
   plugin's exports with `nm -D`, and watch the loader with `LD_DEBUG=libs`.
   Build a tiny library and make a program find it three ways:
   `LD_LIBRARY_PATH`, an `$ORIGIN` RUNPATH, and `ldconfig`. Compare
   `readelf -d` on the build-tree and installed binaries.
3. **gdb and core dumps.** Use a debug build (`linux-gcc-debug`). Crash the
   daemon under gdb, get `thread apply all bt`, and name each thread. Write
   a core and debug it post mortem. Find out where cores really go on your
   system (`core_pattern`, `coredumpctl`) and what `--core-dumps` changes.
4. **systemd.** Write user units (`~/.config/systemd/user`) for socket
   activation with `Type=notify`. Connect before the service runs; reload;
   `kill -9` it and keep a client connected across the restart. Read the
   journal with `-o verbose` and `-p warning`. Check the limits in
   `/proc/<pid>/limits` and the cgroup in `/proc/<pid>/cgroup`.
5. **valgrind and perf.** Run the daemon under memcheck with `--track-fds`.
   Profile a search with perf if your kernel allows it. On WSL it usually
   doesn't; find out why and write down what you would run.
6. **Namespaces and cgroups.** Use `unshare` to start the daemon in a new
   network namespace and show that a path socket still reaches it. Put a
   process in a scope with `MemoryMax` and `TasksMax` and read the cgroup
   files. Then read the hardening section of the service unit and explain
   each line.

## Going further

- **Fewer syscalls:** replace the per-client `read`/`send` with `io_uring`.
  What changes in the loop's shape?
- **Seccomp:** add a seccomp filter of your own (`SystemCallFilter=` is the
  systemd version) and find the syscall you forgot.
- **Two packages:** split the package into `chess-analyzerd` and the GUI
  with CPack components.

## Interview questions this track answers

- What is the difference between edge- and level-triggered epoll? When is
  edge-triggered worth its pitfalls?
- How do you handle signals in a multi-threaded server? Why is a signal
  handler a bad place for real work?
- What may a child do between `fork` and `exec`, and why? What does
  `posix_spawn` buy you?
- Why does every fd need `O_CLOEXEC`, and why at creation rather than with
  `fcntl` afterwards?
- What is a zombie process? How do pidfds fix PID reuse races?
- How does systemd socket activation let a daemon restart without dropping
  connections?
- How do you version a plugin ABI? What may change without a new major
  version?
- Why might a process die with SIGPIPE, and how do you prevent it?
- How does the dynamic loader find a library? What is `$ORIGIN`, and why
  is `LD_LIBRARY_PATH` a poor fix for deployment?
- What are namespaces and cgroups, and how do they make a container?

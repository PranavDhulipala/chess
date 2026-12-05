# Track 6 lab: looking inside chess_analyzerd

All output below is real. It was captured on WSL2 (Ubuntu 24.04, kernel 6.18,
GCC 14, Stockfish 16) against the `linux-gcc` build
(`build/linux-gcc/stage/bin/chess_analyzerd`). Timestamps and PIDs are
trimmed or shortened in a few places. In the commands, `$B` is the stage
directory and `$S` is a socket path.

## 1. strace: the daemon's whole life in syscalls

```text
strace -f -tt -o trace.out -e trace=epoll_create1,epoll_ctl,epoll_wait,socket,bind,listen,\
accept4,read,sendto,signalfd4,timerfd_create,timerfd_settime,eventfd2,openat,unlink,exit_group \
  $B/bin/chess_analyzerd --socket /tmp/lab.sock --no-plugins &
chess_analyze --socket /tmp/lab.sock book <startpos FEN>; pkill -TERM chess_analyzerd
```

```text
signalfd4(-1, [HUP INT TERM], 8, SFD_CLOEXEC|SFD_NONBLOCK) = 3
epoll_create1(EPOLL_CLOEXEC) = 4
eventfd2(0, EFD_CLOEXEC|EFD_NONBLOCK) = 5
socket(AF_UNIX, SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK, 0) = 6
bind(6, {sa_family=AF_UNIX, sun_path="/tmp/lab.sock"}, 110) = 0
listen(6, 4096)   = 0
openat(AT_FDCWD, ".../stage/share/chesscpp/book.bin", O_RDONLY|O_CLOEXEC) = 9
timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC|TFD_NONBLOCK) = 9
timerfd_settime(9, 0, {it_interval={tv_sec=1, tv_nsec=0}, it_value={tv_sec=1, tv_nsec=0}}, NULL) = 0
epoll_ctl(4, EPOLL_CTL_ADD, 6, {events=EPOLLIN, data={u32=6, u64=4294967302}}) = 0
epoll_ctl(4, EPOLL_CTL_ADD, 5, {events=EPOLLIN, data={u32=5, u64=8589934597}}) = 0
epoll_ctl(4, EPOLL_CTL_ADD, 9, {events=EPOLLIN, data={u32=9, u64=12884901897}}) = 0
epoll_ctl(4, EPOLL_CTL_ADD, 3, {events=EPOLLIN, data={u32=3, u64=17179869187}}) = 0
epoll_wait(4, [{events=EPOLLIN, data={u32=6, u64=4294967302}}], 64, -1) = 1
accept4(6, NULL, NULL, SOCK_CLOEXEC|SOCK_NONBLOCK) = 10
epoll_ctl(4, EPOLL_CTL_ADD, 10, {events=EPOLLIN|EPOLLRDHUP|EPOLLET, data={u32=10, u64=21474836490}}) = 0
accept4(6, NULL, NULL, SOCK_CLOEXEC|SOCK_NONBLOCK) = -1 EAGAIN (Resource temporarily unavailable)
epoll_wait(4, [{events=EPOLLIN, data={u32=10, u64=21474836490}}], 64, -1) = 1
read(10, "book rnbqkbnr/pppppppp/8/8/8/8/P"..., 4096) = 62
read(10, 0x7ffc6df33210, 4096) = -1 EAGAIN (Resource temporarily unavailable)
sendto(10, "ok book e2e4 16 d2d4 10 c2c4 2 g"..., 38, MSG_NOSIGNAL, NULL, 0) = 38
epoll_wait(4, [{events=EPOLLIN|EPOLLHUP|EPOLLRDHUP, data={u32=10, u64=21474836490}}], 64, -1) = 1
epoll_ctl(4, EPOLL_CTL_DEL, 10, NULL) = 0
epoll_wait(4, [{events=EPOLLIN, data={u32=3, u64=17179869187}}], 64, -1) = 1
read(3, "\17\0\0\0\0\0\0\0\0\0\0\0A9\0\0\350\3\0\0\0\0\0\0\0\0\0\0\0\0\0\0"..., 128) = 128
epoll_ctl(4, EPOLL_CTL_DEL, 6, NULL) = 0
unlink("/tmp/lab.sock") = 0
exit_group(0)     = ?
```

What this shows:

- **Every fd is created close-on-exec.** You can see `SFD_CLOEXEC`,
  `EPOLL_CLOEXEC`, `EFD_CLOEXEC`, `SOCK_CLOEXEC` and `O_CLOEXEC`. None of them
  needs a separate `fcntl`, so there is no window in which a concurrent
  `fork` could leak one.
- **mmap lets the fd go.** The book was opened as fd 9, mmap'ed and closed at
  once. The next fd created, the timerfd, reuses number 9. The mapping keeps
  the file alive, not the descriptor.
- **The epoll user data is not just the fd.** The `u64` is
  `generation << 32 | fd`. When fd 10 is closed and a new client gets fd 10
  inside the same `epoll_wait` batch, the generation tells the loop that the
  event is stale.
- **Edge-triggered clients drain until EAGAIN.** Clients are registered with
  `EPOLLET`. Each wakeup is followed by reads until `EAGAIN`; the same is true
  for `accept4` on the listener.
- **The reply uses `MSG_NOSIGNAL`.** A client that went away gives `EPIPE`
  instead of a fatal `SIGPIPE`.
- **SIGTERM is just a read.** The signal is read as a 128-byte
  `signalfd_siginfo` (`\17` = 15 = SIGTERM). Shutdown then removes the
  listener, unlinks the socket and exits normally. No async handler runs.

### strace -c: where the time goes

200 pipelined pings on one connection, then 200 separate connections:

```text
% time     seconds  usecs/call     calls    errors syscall
------ ----------- ----------- --------- --------- ----------------
 22.22    0.015952          26       603           epoll_wait
 19.75    0.014182          34       408       201 read
 16.67    0.011973          29       402       201 accept4
 15.83    0.011366          27       407           epoll_ctl
 12.49    0.008968          44       201           sendto
  9.22    0.006622          31       213           close
```

The 201 `read` errors and 201 `accept4` errors are the `EAGAIN`s that end
each edge-triggered drain. That is one wasted syscall per wakeup, and it is
the price of `EPOLLET`. In level-triggered mode (`--level-triggered`) the
loop reads once and lets `epoll_wait` call again instead. Under strace each
syscall costs about 30 µs; without it they cost about 1 µs.

`strace -p <pid>` (attaching to a running daemon) fails here with
`Operation not permitted`. Ubuntu sets `kernel.yama.ptrace_scope=1`, which
means you may only trace your own descendants. Either start the daemon
under strace, or use `sudo`.

## 2. ltrace: library calls

The client, run against a socket that does not exist:

```text
$ ltrace -e 'socket+connect+getenv+strlen' chess_analyze --socket /tmp/nonexistent.sock ping
chess_analyze->getenv("CHESS_ANALYZERD_SOCKET")  = nil
chess_analyze->getenv("XDG_RUNTIME_DIR")         = "/run/user/1000"
chess_analyze->socket(1, 524289, 0)              = 3
chess_analyze->connect(3, 0x7fff9d820630, 110, 0x789286b2c53b) = 0xffffffff
/tmp/nonexistent.sock: No such file or directory (is chess_analyzerd running?)
+++ exited (status 2) +++
```

`524289` is `SOCK_STREAM | SOCK_CLOEXEC` (1 | 0x80000). Exit status 2 means
"could not connect".

The plugin loader in the daemon:

```text
$ ltrace -e 'dlopen+dlsym+dlclose+dlerror' chess_analyzerd --socket /tmp/lab.sock
chess_analyzerd->dlopen(".../lib/chesscpp/plugins/center.so", 2)  = 0x5c5df027fe20
chess_analyzerd->dlsym(0x5c5df027fe20, "chess_plugin_entry_v1") = 0x7d96436cd200
chess_analyzerd->dlopen(".../lib/chesscpp/plugins/material.so", 2) = 0x5c5df0280f90
chess_analyzerd->dlsym(0x5c5df0280f90, "chess_plugin_entry_v1") = 0x7d96436c84e0
... serving, SIGTERM ...
chess_analyzerd->dlclose(0x5c5df027fe20)         = 0
chess_analyzerd->dlclose(0x5c5df0280f90)         = 0
```

The flag value `2` is `RTLD_NOW` (`RTLD_LOCAL` is 0). Missing symbols
therefore fail at `dlopen`, not in the middle of a request. The plugins are
closed only after the server, the last user of their function pointers, has
been destroyed.

A plugin exports exactly one symbol, because it is built with
`-fvisibility=hidden`:

```text
$ nm -D --defined-only material.so
00000000000014e0 T chess_plugin_entry_v1
```

## 3. perf (not available here)

```text
$ which perf                      # nothing
$ cat /proc/sys/kernel/perf_event_paranoid
2
$ ls /usr/lib/linux-tools*
ls: cannot access '/usr/lib/linux-tools*': No such file or directory
```

perf has to match the running kernel. WSL runs Microsoft's kernel (6.18
here), and Ubuntu has no `linux-tools-<version>` package for it. The usual
workarounds are:

- Build `tools/perf` from the matching WSL2 kernel source.
- Run `/usr/lib/linux-tools/*/perf` from any installed `linux-tools-generic`
  package. It mostly works.
- Use a VM or bare-metal Ubuntu.

Even then, the WSL kernel exposes few hardware PMU events, so `perf stat -e
cycles` may report `<not supported>`. Software events (`task-clock`,
`context-switches`, `page-faults`) and `perf record -e cpu-clock` with call
graphs work. On real hardware, try this:

```text
perf stat -e task-clock,context-switches,page-faults ./chess_analyzerd ...
perf record -g --call-graph dwarf -p $(pidof stockfish) -- sleep 5 && perf report
perf trace -s -p $(pidof chess_analyzerd)          # strace-like, much lower overhead
```

`perf_event_paranoid=2` means that, without CAP_PERFMON, you may only
profile your own processes in user space.

## 4. gdb: a live crash and a core file

### Core dumps are not where you think

```text
$ cat /proc/sys/kernel/core_pattern
|/wsl-capture-crash %t %E %p %s
$ ulimit -c
0
```

The default soft core limit is 0. `chess_analyzerd --core-dumps` raises
`RLIMIT_CORE` to the hard limit (`/proc/<pid>/limits` shows
`Max core file size 0 unlimited` before that). Even then, a `|` pattern
pipes the core to a program: WSL's crash collector here, and
`systemd-coredump` on a normal Ubuntu, where you would use
`coredumpctl list` and `coredumpctl gdb`. Changing `core_pattern` needs
root, so this lab writes the core from gdb instead.

### Live: a debug build under gdb, SIGSEGV from outside

```text
$ gdb -q -batch -ex 'handle SIGPIPE nostop noprint' -ex run -ex 'info threads' -ex 'bt 8' \
      -ex 'generate-core-file /tmp/core.analyzerd' -ex kill \
      --args build/linux-gcc-debug/stage/bin/chess_analyzerd --socket /tmp/gdb.sock --engine /usr/games/stockfish
# (other shell) chess_analyze --socket /tmp/gdb.sock ping; kill -SEGV $(pgrep -x chess_analyzerd)

Thread 1 "chess_analyzerd" received signal SIGSEGV, Segmentation fault.
0x00007ffff792a292 in epoll_wait (epfd=4, events=0x7fffffffda20, maxevents=64, timeout=-1)
  Id   Target Id                                           Frame
* 1    Thread 0x7ffff7e94740 (LWP 16301) "chess_analyzerd" epoll_wait (epfd=4, ..., timeout=-1)
  2    Thread 0x7ffff77ff6c0 (LWP 16328) "chess_analyzerd" __GI___libc_read (nbytes=4096, buf=..., fd=6)
  3    Thread 0x7ffff6ffe6c0 (LWP 16353) "chess_analyzerd" __futex_abstimed_wait_common64 (...)
#0  epoll_wait (epfd=4, events=0x7fffffffda20, maxevents=64, timeout=-1) at .../epoll_wait.c:30
#1  chess::daemon::EventLoop::run_once (this=0x7fffffffe208, timeout=-1ms) at src/daemon/event_loop.cpp:62
#2  chess::daemon::EventLoop::run (this=0x7fffffffe208) at src/daemon/event_loop.cpp:88
#3  chess::daemon::Server::run (this=0x7fffffffe150) at src/daemon/server.cpp:132
#4  (anonymous namespace)::run_daemon (o=...) at apps/analyzerd_main.cpp:183
#5  main (argc=5, argv=0x7fffffffe6c8) at apps/analyzerd_main.cpp:208
Saved corefile /tmp/core.analyzerd
```

Read the threads like this:

- **Thread 1** is the event loop, idle in `epoll_wait` with an infinite
  timeout. The 1 s housekeeping timerfd is one of its fds.
- **Thread 2** is the UCI reader of the engine client (track 4), blocked
  reading Stockfish's stdout pipe (fd 6).
- **Thread 3** is the engine worker, waiting on its request queue (a futex).

The signal mask matters here. `SIGTERM` would *not* have stopped the
process this way: it is blocked and arrives on the signalfd. `SIGSEGV`
cannot usefully be blocked.

### Post mortem

```text
$ file /tmp/core.analyzerd
/tmp/core.analyzerd: ELF 64-bit LSB core file, x86-64, version 1 (SYSV), SVR4-style,
  from '.../chess_analyzerd --socket /tmp/gd', real uid: 1000, ..., platform: 'x86_64'
$ gdb -q -batch -ex 'info threads' -ex 'bt 6' build/linux-gcc-debug/stage/bin/chess_analyzerd /tmp/core.analyzerd
Core was generated by `.../chess_analyzerd --socket /tmp/gd'.
Program terminated with signal SIGSEGV, Segmentation fault.
#0  epoll_wait (epfd=4, events=0x7fffffffda20, maxevents=64, timeout=-1) at .../epoll_wait.c:30
#1  chess::daemon::EventLoop::run_once (...) at src/daemon/event_loop.cpp:62
#2  chess::daemon::EventLoop::run (...) at src/daemon/event_loop.cpp:88
...
```

The core is 86 MB, mostly Stockfish's hash table, which this process does
not even own. Shared mappings and the engine's 16 MB default hash are
counted in what gets dumped. `coredump_filter` (`/proc/<pid>/coredump_filter`)
selects which mapping types are written. The command line in the ELF note
is cut at 80 bytes (`/tmp/gd`). Keep the binary that produced a core: gdb
needs the same build ID to resolve symbols.

A tip: gdb's own command line contains the daemon's arguments, so
`pkill -f 'chess_analyzerd --socket ...'` matches gdb too. Our first attempt
crashed gdb itself. Use `pgrep -x <name>` (exact process name) or a pid.

## 5. valgrind: leaks and file descriptors

```text
$ valgrind --leak-check=full --track-fds=yes chess_analyzerd --socket $S
# ping, eval, analyze (with Stockfish), then SIGTERM
==PID== FILE DESCRIPTORS: 4 open (3 std) at exit.
==PID== Open file descriptor 7: /dev/ptmx
==PID==     in use at exit: 0 bytes in 0 blocks
==PID==   total heap usage: 208 allocs, 208 frees, 155,290 bytes allocated
==PID== All heap blocks were freed -- no leaks are possible
==PID== ERROR SUMMARY: 0 errors from 0 contexts (suppressed: 0 from 0)
```

The results:

- **No leaks and no invalid accesses**, across the event loop, the engine
  thread, the mmap'ed book and the dlopen'ed plugins.
- **`--track-fds` finds one fd still open: fd 7 `/dev/ptmx`.** It is not
  ours. It was inherited from the WSL terminal, which leaked a pty master
  into everything it starts. That is exactly why `spawn()` calls
  `close_range(3 + n, ~0U, CLOSE_RANGE_CLOEXEC)` in the child. Without
  that, Stockfish inherited fd 7 too, and the `Daemon.EveryDescriptorItOpensIsCloseOnExec`
  test caught it.

Valgrind slows the daemon down about 20 to 50 times. Wait for the socket
to appear (as the tests' `wait_for_socket` does) before you connect.

## 6. ldd, rpath, $ORIGIN and LD_LIBRARY_PATH

The daemon needs nothing beyond the C/C++ runtime:

```text
$ ldd $B/bin/chess_analyzerd
	linux-vdso.so.1
	libstdc++.so.6 => /lib/x86_64-linux-gnu/libstdc++.so.6
	libm.so.6 => /lib/x86_64-linux-gnu/libm.so.6
	libgcc_s.so.1 => /lib/x86_64-linux-gnu/libgcc_s.so.1
	libc.so.6 => /lib/x86_64-linux-gnu/libc.so.6
	/lib64/ld-linux-x86-64.so.2
```

`libdl` is not listed, because since glibc 2.34 `dlopen` lives in libc.

How the dynamic loader finds a library, shown with a tiny `libanswer.so`:

```text
--- no rpath:
	libanswer.so => not found
app/bin/plain: error while loading shared libraries: libanswer.so: cannot open shared object file
--- LD_LIBRARY_PATH:
$ LD_LIBRARY_PATH=app/lib app/bin/plain
answer=42
--- $ORIGIN rpath (-Wl,-rpath,'$ORIGIN/../lib'):
 0x000000000000001d (RUNPATH)            Library runpath: [$ORIGIN/../lib]
	libanswer.so => /tmp/rp/app/bin/../lib/libanswer.so
$ mv app moved && moved/bin/origin
answer=42
```

The search order is `DT_RPATH` (deprecated), then `LD_LIBRARY_PATH`, then
`DT_RUNPATH`, then `/etc/ld.so.cache`, then the default directories. Modern
linkers write RUNPATH, so `LD_LIBRARY_PATH` wins over it. RUNPATH also
applies only to the binary's *direct* dependencies, not to theirs.
`$ORIGIN` makes a tree relocatable. Setuid binaries ignore both
`LD_LIBRARY_PATH` and `$ORIGIN`.

CMake does the same thing for build trees. It writes a RUNPATH into
build-tree binaries and pads it (`[::::::::]` when there is nothing to
add) so `install()` can rewrite it in place. The installed copy has none:

```text
$ readelf -d ~/debroot/usr/sbin/chess_analyzerd | grep -E 'RPATH|RUNPATH'
(no RPATH/RUNPATH in the packaged binary)
```

The daemon finds its *plugins* the same way `$ORIGIN` would. It reads
`/proc/self/exe` and goes from `<prefix>/sbin` or `<prefix>/bin` up to
`<prefix>/lib/chesscpp/plugins`. As a result, the build stage tree, `/usr`
and an unpacked `.deb` (`dpkg -x`) all work without configuration.

`LD_DEBUG=libs` shows the loader at work, including plugin
constructors and destructors:

```text
$ LD_DEBUG=libs chess_analyzerd --socket $S
     find library=libstdc++.so.6 [0]; searching
      search cache=/etc/ld.so.cache
       trying file=/lib/x86_64-linux-gnu/libstdc++.so.6
     calling init: .../lib/chesscpp/plugins/center.so
     calling init: .../lib/chesscpp/plugins/material.so
     calling fini: .../lib/chesscpp/plugins/center.so [0]
```

## 7. systemd: socket activation, notify, journald, limits

Socket activation without systemd, using its helper:

```text
$ systemd-socket-activate -l /tmp/lab.sock chess_analyzerd --no-plugins
Listening on /tmp/lab.sock as 3.
Communication attempt on fd 3.
Execing .../chess_analyzerd (.../chess_analyzerd --no-plugins)
... info: serving on an inherited socket (edge-triggered, 0 plugin(s), 145 book entries)
```

Next, a user unit pair (`~/.config/systemd/user/chess-lab.{socket,service}`).
It uses `Type=notify`, `MemoryMax=256M`, `TasksMax=32`, `LimitNOFILE=4096`
and `Restart=on-failure`:

```text
$ systemctl --user start chess-lab.socket
     Active: active (listening)
     Listen: /run/user/1000/chess-lab.sock (Stream)
$ chess_analyze --socket $XDG_RUNTIME_DIR/chess-lab.sock analyze movetime=200 <startpos>
ok bestmove e2e4 | 1 +0.37 d13 e2e4 e7e5
$ systemctl --user status chess-lab.service
     Active: active (running) since ...; 212ms ago
TriggeredBy: ● chess-lab.socket
   Main PID: 16500 (chess_analyzerd)
     Status: "serving"
      Tasks: 5 (limit: 32)
     Memory: 108.4M (max: 256.0M available: 147.5M peak: 108.4M)
     CGroup: /user.slice/user-1000.slice/user@1000.service/app.slice/chess-lab.service
             ├─16500 .../chess_analyzerd --engine /usr/games/stockfish
             └─16501 /usr/games/stockfish
$ grep -E 'open files|core file' /proc/16500/limits
Max core file size        0                    unlimited            bytes
Max open files            4096                 4096                 files
```

Here is what each part of that status means:

- **`Status: "serving"`** is our `sd_notify("READY=1\nSTATUS=serving")`.
  The unit is not "started" until it arrives, so clients never connect to a
  half-initialised daemon. The socket would hold them anyway.
- **The first connection started the service.** systemd passed the
  listening socket as fd 3 (`LISTEN_FDS=1`).
- **Stockfish is in the same cgroup.** `MemoryMax` and `TasksMax` cover the
  whole service, children included, and `systemctl stop` kills them all.

Reload, crash and restart, then a clean stop, as recorded in the journal:

```text
$ systemctl --user reload chess-lab.service      # ExecReload=kill -HUP $MAINPID
$ kill -9 $MAINPID; sleep 1.5; chess_analyze ping
ok pong
$ journalctl --user -u chess-lab.service -o short-precise
18:00:20.195704 systemd[511]: Starting chess-lab.service...
18:00:20.197573 chess_analyzerd[16500]: plugin center: central control: pieces on d4/e4/d5/e5 and around them
18:00:20.413161 chess_analyzerd[16500]: engine: Stockfish 16
18:00:20.413325 chess_analyzerd[16500]: serving on an inherited socket (edge-triggered, 2 plugin(s), 145 book entries)
18:00:20.413450 systemd[511]: Started chess-lab.service.
18:00:20.679865 systemd[511]: Reloading chess-lab.service...
18:00:20.681793 chess_analyzerd[16500]: SIGHUP: reloading the opening book
18:00:20.682237 systemd[511]: Reloaded chess-lab.service.
18:00:20.986602 systemd[511]: chess-lab.service: Main process exited, code=killed, status=9/KILL
18:00:20.990221 systemd[511]: chess-lab.service: Failed with result 'signal'.
18:00:22.193519 systemd[511]: chess-lab.service: Scheduled restart job, restart counter is at 1.
18:00:22.405858 chess_analyzerd[16522]: serving on an inherited socket (edge-triggered, 2 plugin(s), 145 book entries)
18:00:22.501222 chess_analyzerd[16522]: shutting down (TERM): 0 client(s), 0 analysis(es) in flight
18:00:22.501222 chess_analyzerd[16522]: stopped after 1 request(s)
18:00:22.507312 systemd[511]: Stopped chess-lab.service.
```

A few things to notice:

- **The reload follows the notify protocol.** systemd printed "Reloaded"
  only after the daemon sent `RELOADING=1` and then `READY=1`.
- **The `ping` after `kill -9` was not lost.** The socket stayed open in
  systemd while the service restarted, and the connection waited in the
  backlog.
- **Under journald the daemon writes no timestamp or pid of its own.**
  It notices `JOURNAL_STREAM` matches its stderr and switches to `<6>message`
  lines. journald adds the metadata as structured fields:

```text
$ journalctl --user SYSLOG_IDENTIFIER=chess_analyzerd -o verbose -n 1
    PRIORITY=6
    _TRANSPORT=stdout
    SYSLOG_IDENTIFIER=chess_analyzerd
    _SYSTEMD_USER_UNIT=chess-lab.service
    _PID=15020
    MESSAGE=stopped after 1 request(s)
```

`journalctl -p warning` filters on that `PRIORITY`. Our `<4>` warnings
appear there, and `<6>` info lines do not.

## 8. Namespaces and cgroups (overview)

A process lives in one instance of each namespace type:

```text
$ ls -l /proc/self/ns
cgroup -> cgroup:[4026532212]   ipc -> ipc:[4026532201]   mnt -> mnt:[4026532213]
net -> net:[4026531833]         pid -> pid:[4026532215]   time -> time:[4026531834]
user -> user:[4026531837]       uts -> uts:[4026532214]
```

A user namespace lets an unprivileged user create the others. Inside it,
the user is root, but only in that namespace:

```text
$ unshare --user --map-root-user --net --pid --fork --mount-proc sh -c 'id -u; echo $$; ps -e'
inside: uid=0 pid=1
    PID TTY          TIME CMD
      1 pts/2    00:00:00 sh
      4 pts/2    00:00:00 ps
```

The shell is pid 1 in its new PID namespace. Note that `ls /sys/class/net`
still showed `eth0`, because `/sys` was not remounted, even though the
network namespace has only a down `lo`. Mount namespaces are what make
containers look consistent.

`PrivateNetwork=yes` in our unit relies on this: **path-based Unix sockets
cross network namespaces**, because they are reached through the
filesystem. Abstract sockets (`@name`) are per network namespace.

```text
$ unshare --user --map-root-user --net chess_analyzerd --socket /tmp/ns.sock &
$ chess_analyze --socket /tmp/ns.sock ping
ok pong
$ readlink /proc/<daemon>/ns/net /proc/self/ns/net
net:[4026532264]
net:[4026531833]
```

cgroups v2 is one hierarchy. A process's cgroup is a directory of control
files:

```text
$ stat -fc %T /sys/fs/cgroup
cgroup2fs
$ systemd-run --user --scope -p MemoryMax=20M -p TasksMax=5 sh -c '...'
0::/user.slice/user-1000.slice/user@1000.service/app.slice/chess-scope-demo.scope
20971520          # memory.max
5                 # pids.max
```

Our service unit sets `MemoryMax=512M` and `TasksMax=64`. These are cgroup
limits on the whole service: the OOM killer acts inside the cgroup, and
`fork` fails with `EAGAIN` beyond 64 tasks. `LimitNOFILE` is different. It
is a per-process rlimit, inherited across `fork`/`exec`. A container is
roughly "all namespaces + a cgroup + a root filesystem + dropped
capabilities + seccomp", and the hardening section of
`packaging/systemd/chess-analyzerd.service.in` applies most of those
ingredients without an image.

## 9. The package

```text
$ cpack --config build/linux-gcc/CPackConfig.cmake      # -> chesscpp_0.2.0_amd64.deb
$ dpkg-deb -c chesscpp_0.2.0_amd64.deb | awk '{print $6}' | grep -v '/$'
./usr/bin/ChessCpp
./usr/bin/chess_analyze
./usr/lib/chesscpp/plugins/center.so
./usr/lib/chesscpp/plugins/material.so
./usr/lib/systemd/system/chess-analyzerd.service
./usr/lib/systemd/system/chess-analyzerd.socket
./usr/sbin/chess_analyzerd
./usr/share/chesscpp/book.bin
$ dpkg-deb -f chesscpp_0.2.0_amd64.deb Depends
libc6 (>= 2.38), libgcc-s1 (>= 4.3), libqt6core6t64 (>= 6.4.0), libqt6gui6t64 (>= 6.4.0),
libqt6widgets6t64 (>= 6.3.0), libstdc++6 (>= 13.1)
$ dpkg -x chesscpp_0.2.0_amd64.deb ~/debroot && ~/debroot/usr/sbin/chess_analyzerd --socket $S &
$ ~/debroot/usr/bin/chess_analyze --socket $S eval <startpos>
ok eval center +0 material +0 total +0
```

The binaries follow the FHS layout:

- `sbin` holds the daemon.
- `bin` holds the user tools.
- `lib/<pkg>` holds private plugins that are not on the linker path.
- `share` holds architecture-independent data.
- `lib/systemd/system` holds the vendor units.
- `/etc/default/chess-analyzerd` holds admin overrides. It is read via
  `EnvironmentFile=-`, where the `-` means the file is optional.

`dpkg-shlibdeps` computed `Depends` from the ELF `NEEDED` entries and the
symbol versions each binary uses. The Qt app (`ChessCpp`, from track 7's
install rule) is in the same package, so the Qt libraries appear too. A
real distribution would split this into `chesscpp` (the GUI) and
`chess-analyzerd` (the daemon), with separate CPack components.

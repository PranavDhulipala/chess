# Track 11 lab notes: security and release engineering

This is the reference write-up for the track 11 labs. In your starter copy,
your own notes replace this file.

All output below is real unless a section says otherwise. It was captured on
WSL 2 (Ubuntu 24.04, GCC 14.2, clang 18.1) on 2026-12-05. Long ASan stacks
are trimmed to the frames that matter.

## 1. Fuzzing a planted bug

### Building the fuzzers with clang 18

The `linux-clang-fuzz` preset (track 3) asks for clang 19. Ubuntu 24.04 ships
clang 18 by default, and clang 18 with libstdc++ 14 does not see
`std::expected`: libstdc++ only enables it when `__cpp_concepts >= 202002L`,
and clang 18 reports `201907L`. Until `clang-19` is installed, this
configures a working fuzz build:

```text
cmake -S . -B build/fuzz -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_C_COMPILER=clang-18 -DCMAKE_CXX_COMPILER=clang++-18 \
    -DCHESSCPP_FUZZ=ON -DCHESSCPP_SANITIZERS="address;undefined" -DCHESSCPP_BUILD_APP=OFF \
    "-DCMAKE_CXX_FLAGS=-U__cpp_concepts -D__cpp_concepts=202002L -Wno-builtin-macro-redefined"
```

### The project's own targets (60 s each, ASan + UBSan)

```text
fuzz_fen              Done 2220470 runs in 61 second(s)
fuzz_pgn              Done  267505 runs in 61 second(s)
fuzz_daemon_protocol  Done  625847 runs in 61 second(s)
```

None of them found anything. The daemon protocol target lives at
`build/fuzz/fuzz_daemon_protocol`, not under `build/fuzz/fuzz/`, because it
is added from the top-level `CMakeLists.txt` after `src/daemon`.

### The lab decoder

```text
$ mkdir -p /tmp/t11-lab && cd /tmp/t11-lab
$ ~/track11/build/fuzz/fuzz/lab_fuzz_framed_decoder /tmp/t11-lab ~/track11/labs/track11/corpus -max_total_time=120
INFO: seed corpus: files: 3 min: 3b max: 14b total: 25b rss: 31Mb
#4      INITED cov: 16 ft: 22 corp: 2/17b exec/s: 0 rss: 32Mb
#5      NEW    cov: 18 ft: 25 corp: 3/20b lim: 14 exec/s: 0 rss: 32Mb L: 3/14 MS: 1 ChangeBinInt-
#6      NEW    cov: 19 ft: 26 corp: 4/22b lim: 14 exec/s: 0 rss: 32Mb L: 2/14 MS: 1 EraseBytes-
#18     NEW    cov: 20 ft: 36 corp: 5/32b lim: 14 exec/s: 0 rss: 33Mb L: 10/14 MS: 2 CopyPart-InsertRepeatedBytes-
#20     REDUCE cov: 20 ft: 36 corp: 5/31b lim: 14 exec/s: 0 rss: 33Mb L: 1/14 MS: 2 ChangeByte-EraseBytes-
==57852==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x502000000b13 ...
READ of size 3 at 0x502000000b13 thread T0
    #0 in __asan_memcpy
    #1 in lab::decode_frames(...) labs/track11/framed_decoder.cpp:17:9
    #2 in LLVMFuzzerTestOneInput labs/track11/fuzz_framed_decoder.cpp:19:5
0x502000000b13 is located 0 bytes after 3-byte region [0x502000000b10,0x502000000b13)
SUMMARY: AddressSanitizer: heap-buffer-overflow ... in __asan_memcpy
MS: 1 ShuffleBytes-; base unit: 897d4ef18de6d8592ed08f06ed08d9205c68054e
0x0,0x3,0x3,
artifact_prefix='./'; Test unit written to ./crash-e82c6ecbd7188b1d6609392088875379eb41a059
```

It took about 20 executions, well under a second.

**Reading the report.** It is a *read*, 3 bytes, starting exactly at the end
of a 3-byte heap block. The heap block is libFuzzer's copy of the input,
`00 03 03`: a header that says "3 bytes of payload, type 3", and then no
payload. Line 17 is the `memcpy`. The check before it is
`if (len > size)`. It compares the length with the *whole* input, not with
what is left after `pos + 3`, so a frame can claim bytes that are not there.

There is a second bug behind the first: `Frame::payload` is 256 bytes, and
a 16-bit length can be up to 65535. With a large enough input, the same
`memcpy` also *writes* past `payload`. The fuzzer finds the read first,
because a 3-byte input is enough to trigger it.

**The fix.** Read every field through `ByteReader`, which never reads past
the end, and check the length against the destination too:

```cpp
bool decode_frames(const std::uint8_t* data, std::size_t size, std::vector<Frame>& out) {
    chess::security::ByteReader in(std::span(reinterpret_cast<const std::byte*>(data), size));
    while (!in.empty()) {
        const auto len = in.u16be();
        const auto type = in.u8();
        if (!len || !type) return false;
        Frame f;
        if (*len > f.payload.size()) return false;  // bigger than the frame can hold
        const auto payload = in.bytes(*len);          // and no more than is left
        if (!payload) return false;
        f.type = *type;
        f.length = *len;
        std::memcpy(f.payload.data(), payload->data(), payload->size());
        out.push_back(f);
    }
    return true;
}
```

`length_prefixed` does not fit here as-is, because the type byte sits
between the length and the payload. Two separate checks are clearer anyway:
one against the destination, one against the input.

With the fix applied (in a scratch copy, because the lab file keeps its
bug), the crash input runs cleanly and a fresh 60-second run finds nothing:

```text
Running: crash-e82c6ecbd7188b1d6609392088875379eb41a059
Executed crash-e82c6ecbd7188b1d6609392088875379eb41a059 in 0 ms
...
Done 4117824 runs in 61 second(s)
```

In a real project, the crash file then goes into `fuzz/corpus/regressions/`
so that the `fuzz_seeds` test replays it on every build.

## 2. Watching the sandbox work

The two sandbox tests that run `security_probe socket`, traced with strace
(child PIDs only, trimmed):

```text
$ strace -f -e trace=socket,seccomp,prctl ./security_tests \
    --gtest_filter=Sandbox.ForbiddenSyscallKillsTheChild:Sandbox.ForbiddenSyscallFailsWithEpermInErrnoMode
63869 prctl(PR_CAPBSET_DROP, 0x3f /* CAP_??? */) = -1 EPERM (Operation not permitted)
63869 prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0) = 0
63869 prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) = 0
63869 prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, {len=86, filter=0x55c0445d7b40}) = 0
63869 socket(AF_INET, SOCK_STREAM, IPPROTO_IP) = 41
63869 +++ killed by SIGSYS (core dumped) +++
63868 --- SIGCHLD {si_signo=SIGCHLD, si_code=CLD_DUMPED, si_pid=63869, si_status=SIGSYS, ...} ---
63870 prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) = 0
63870 socket(AF_INET, SOCK_STREAM, IPPROTO_IP) = -1 EPERM (Operation not permitted)
[       OK ] Sandbox.ForbiddenSyscallKillsTheChild (52 ms)
[       OK ] Sandbox.ForbiddenSyscallFailsWithEpermInErrnoMode (71 ms)
```

What the trace shows:

- The order matters. Capabilities are dropped first, then `no_new_privs`,
  then the filter. An unprivileged process may only install a filter once
  `no_new_privs` is set.
- `PR_CAPBSET_DROP` fails with `EPERM` for a non-root user. That is
  expected: only a process holding `CAP_SETPCAP` can shrink the bounding
  set. An unprivileged process has nothing in it to use anyway. The sandbox
  treats this failure as non-fatal.
- `= 41` on the killed `socket` call is strace showing the syscall number
  (41 is `socket` on x86-64). The kernel never ran the call: the filter
  returned `SECCOMP_RET_KILL_PROCESS`, and the child died with `SIGSYS`
  before it could print. The test sees exit code `128 + SIGSYS` (159).
- In `Errno` mode the same call returns `EPERM` and the probe carries on.

**Which mode suits a production daemon?** Kill. A process that makes a
syscall its policy never expected is either buggy or compromised. An `EPERM`
lets an exploit probe the policy and retry another way, and a daemon that
ignores the error keeps running in an unknown state. Use `Errno` while you
develop a policy, so the program tells you what it needs, or to give a
library a soft "no" for a call it can live without (for example
`socket` for an optional telemetry feature). Log the kills: the audit log
(`type=SECCOMP`) records the syscall number.

The full set of sandbox and crash-handler tests on this machine (Stockfish
at `/usr/games/stockfish`):

```text
CrashHandler.WritesAReportWhenTheProgramCrashes ........   Passed
CrashHandler.IsOptIn ...................................   Passed
Sandbox.ProgramChecksTheArchitectureAndEndsWithAllow ...   Passed
Sandbox.UnsandboxedProbeCanOpenASocket .................   Passed
Sandbox.AllowedProgramRunsNormally .....................   Passed
Sandbox.ForbiddenSyscallKillsTheChild ..................   Passed
Sandbox.ForbiddenSyscallFailsWithEpermInErrnoMode ......   Passed
Sandbox.NoNewPrivsSeccompAndNoCapabilities .............   Passed
Sandbox.OptionalNetworkNamespaceHidesTheInterfaces .....   Passed
Sandbox.AFailingHookFailsTheSpawn ......................   Passed
Sandbox.StockfishPlaysInTheSandbox .....................   Passed
```

(`StockfishPlaysInTheSandbox` is skipped when `CHESSCPP_STOCKFISH` is not set.)

## 3. What hardening buys

A 10-line overflow: `strcpy` of `argv[1]` into `char name[8]`, given 42
bytes. It was built twice with the flags `CHESSCPP_HARDEN` adds, once with
all of them off:

```text
--- plain   (-fno-stack-protector -D_FORTIFY_SOURCE=0 -no-pie -z norelro)
Segmentation fault      (core dumped)
exit 139
--- hardened (-fstack-protector-strong -D_FORTIFY_SOURCE=3 -pie -z relro -z now)
*** buffer overflow detected ***: terminated
Aborted                 (core dumped)
exit 134

FILE   PIE   RELRO    NX   CANARY  FORTIFY  CET
plain  no    none     yes  no      no       yes
hard   yes   full     yes  yes     yes      yes
FAIL: PIE, full RELRO and NX are required (build with -DCHESSCPP_HARDEN=ON)
```

The plain build crashes only by luck: the overwritten return address
happened to be unmapped. With a crafted input, the same bug is a
return-address overwrite, and without PIE the attacker knows every address.
The hardened build never reaches the bad `ret`. `_FORTIFY_SOURCE` knows the
size of `name` at compile time, so it swaps `strcpy` for `__strcpy_chk`,
which aborts before writing a byte past the end. The stack canary would
have caught it next, at function return. Note it is FORTIFY that fires,
not the canary: the cheapest check runs first.

The project itself, built with `-DCHESSCPP_HARDEN=ON`
(`tools/check-hardening.sh --dir build/harden/stage`):

```text
FILE               PIE   RELRO    NX   CANARY  FORTIFY  CET
chess_analyze      yes   full     yes  yes     no       yes
chess_analyzerd    yes   full     yes  yes     yes      yes
chess_book_build   yes   full     yes  yes     no       yes
center.so          yes   full     yes  no      no       yes
material.so        yes   full     yes  no      yes      yes
OK: PIE, full RELRO and NX everywhere
```

How to read the "no"s:

- **FORTIFY "no"** means the binary calls none of the `_chk` functions:
  nothing in it uses a fortifiable libc call on a buffer of known size. It
  does not mean the flag was missing.
- **CANARY "no" on `center.so`** means no function in it has a char array on
  the stack, so `-fstack-protector-strong` had nothing to protect.

**An Ubuntu surprise.** The *non*-hardened `linux-gcc` build of
`chess_analyzerd` also reports yes in every column. Ubuntu's GCC turns on
PIE, `-z relro -z now`, `-fstack-protector-strong`, `-D_FORTIFY_SOURCE=3`
(at `-O1` and up) and `-fcf-protection` by default. `CHESSCPP_HARDEN` still
matters:

- It makes the flags explicit, so the same build is hardened on Fedora,
  Alpine, a vanilla clang or a cross toolchain.
- It adds `-D_GLIBCXX_ASSERTIONS` (bounds-checked `operator[]` and friends
  in libstdc++), which Ubuntu does not enable, and
  `-fstack-clash-protection` for distributions that don't.
- With `check-hardening.sh` in CI, a toolchain change can't silently turn
  any of them off.

## 4. Reproducible builds

`tools/check-reproducible.sh` at the track's final commit builds the
release package twice, in `one/src` and `second-build/nested/src` (different
paths, different lengths), with `CHESSCPP_HARDEN=ON` and
`CHESSCPP_REPRODUCIBLE=ON`:

```text
== files in the package
  same    5515230dabe497a6  ./usr/bin/chess_analyze
  same    9416869b39e140d8  ./usr/lib/libchess_core.a
  same    abeba6571d4ca571  ./usr/lib/chesscpp/plugins/center.so
  same    2525dae6f5810b5a  ./usr/lib/chesscpp/plugins/material.so
  same    67c5a75eb2ec22e5  ./usr/sbin/chess_analyzerd
  same    69a4b0e215504ae1  ./usr/share/chesscpp/book.bin
  ... (26 files, all "same")

== the .deb itself
  ea5361262405a4d5...  chesscpp_0.2.0_amd64.deb (build 1)
  ea5361262405a4d5...  chesscpp_0.2.0_amd64.deb (build 2)

REPRODUCIBLE: chesscpp_0.2.0_amd64.deb sha256 ea5361262405a4d5a9eb5a1710160b8b62c6eef92cead655bd9bb669601b42b9 (SOURCE_DATE_EPOCH=1796495887)
```

What makes it work (`cmake/ChessBuildOptions.cmake` and the script):

- **Paths:** `-ffile-prefix-map=<source>=.` covers `__FILE__`, the debug
  info and assertion messages, and the same for the build directory.
- **Timestamps:** `SOURCE_DATE_EPOCH` comes from the commit time. CPack
  uses it for the tar members in the `.deb`, and the version header uses
  the commit hash, not the build time.
- **Archives:** `ar` runs in deterministic mode (`D`), with no member
  timestamps or uids, so `libchess_core.a` is identical too.
- **Build ID:** it is a hash of the output, so it matches once everything
  else matches. Nothing has to be done about it.
- **Environment:** `LC_ALL=C`, `TZ=UTC` and `umask 022` are pinned by the
  script, because file modes in the package come from the umask.

The SBOM (`tools/generate-sbom.py --deb ...`) is deterministic as well. Two
runs give byte-identical CycloneDX 1.5 files. The serial number is a UUIDv5
derived from the package hash, not a random UUIDv4.

### Breaking it (lab 4)

*Not run for this write-up (two full builds take about ten minutes); the
expected outcome follows.*

- **`__DATE__` / `__TIME__`.** Adding them to `apps/analyzerd_main.cpp` does
  **not** break the check. The script exports `SOURCE_DATE_EPOCH`, and GCC
  uses it for both macros. This is the first surprise of the lab.
- **Something GCC can't pin.** Try a `configure_file` that writes
  `string(TIMESTAMP ...)` with `SOURCE_DATE_EPOCH` ignored, or
  `std::puts(__FILE__)` in a target built without the prefix map.
  `chess_analyzerd` then differs between the two builds, and so does the
  `.deb` hash. Every other file stays `same`.
- **Diagnosing it.** `KEEP=1` keeps both trees.
  `diffoscope one.deb two.deb` shows the differing string; it needs the
  `diffoscope` package.
- **Clean up.** Commit the experiment on a scratch branch and drop it
  afterwards.

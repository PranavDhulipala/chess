# Track 11 · Security and release engineering

**You will build** the defensive layer of ChessCpp and the path from a commit
to a release: a threat model, input limits at every boundary, a seccomp
sandbox for the engine process, hardened TLS settings, safe secret handling,
a crash handler, fuzz targets, hardened and reproducible builds, an SBOM and
a signed release pipeline.

**You will learn** STRIDE threat modelling; integer overflow and how to
check for it without undefined behaviour; length-prefixed parsing that
cannot be lied to; why `memset` does not wipe secrets; seccomp-bpf, Linux
capabilities, `no_new_privs` and namespaces; what "certificate validation"
actually checks; async-signal safety; libFuzzer; compiler and linker
hardening flags; what makes two builds of one commit differ; semantic
versioning; SBOMs; and keyless signing.

```text
python tools/make_exercise.py --track 11 --out ../track11
```

Most of it builds and runs everywhere; the sandbox, the libFuzzer build, the
hardening check and the reproducibility check need Linux (WSL is fine).

## Background

- **Threat model first.** Read [`docs/security/threat-model.md`](../docs/security/threat-model.md)
  before writing code. It draws the trust boundaries (the daemon socket, the
  engine's stdout, files the user opens, plugins, the future network server)
  and lists, per element, what an attacker could do under each STRIDE
  letter: **S**poofing, **T**ampering, **R**epudiation, **I**nformation
  disclosure, **D**enial of service, **E**levation of privilege. Every
  exercise below is a mitigation from one of those tables.
- **Input is hostile until checked.** The classic parser bugs: a length field
  larger than the data that follows (read past the end), a length larger
  than the buffer you copy into (write past the end), a count multiplied
  into an allocation size that overflows, nesting so deep the recursion
  blows the stack, and a "line" that never ends. Limits belong at the
  boundary, before any work is done.
- **Signed overflow is undefined behaviour.** `if (a + b < a)` is not a check:
  the compiler may assume it is false. Test *before* the operation, or use
  `__builtin_add_overflow` / C++26 `std::add_sat` (not in MSVC 19.34).
- **Dead-store elimination.** `memset(key, 0, n)` right before `free` is
  dead code to the optimiser, so the key stays in memory. Use
  `SecureZeroMemory` / `explicit_bzero`, or volatile stores.
- **Least privilege for the engine.** Stockfish is a large C++ program
  parsing our input; if it were compromised it should be able to compute
  and write to its pipe, and nothing else. seccomp-bpf is a tiny program the
  kernel runs on every system call: allow a list, kill the rest.
  `PR_SET_NO_NEW_PRIVS` makes it installable without root and stops setuid
  binaries from regaining privileges.
- **TLS**: encryption without authentication is worthless against an active
  attacker. The client must check the chain *and* that the certificate is
  for the host it meant to reach; OpenSSL checks the chain by default but the
  host name only if you ask (`SSL_set1_host`).
- **Reproducible builds** let anyone check that a binary came from the source
  it claims: the same commit, built twice, gives identical bytes. Builds
  differ because of embedded paths, timestamps, file order, locale, and
  archive metadata; each has a fix (see the reproducible-builds section of `cmake/ChessBuildOptions.cmake`).

## Steps

Do them in order. After each step, build and run `ctest -L track11`
(`security_tests`, `tls_tests` and the `*.seeds` fuzz replays).

1. **Checked arithmetic** (`src/security/bounded.hpp`): `checked_add`,
   `checked_mul` for any integer type. Test before you compute; for `mul`,
   mind the four sign combinations and `min() * -1`. Tests:
   `Checked.*` (one compares against wide arithmetic for *every*
   pair of `int8_t`).
2. **Length-prefixed reader** (`src/security/bounded.cpp`,
   `ByteReader::length_prefixed`): read a 1, 2 or 4-byte big-endian length,
   check it against the caller's maximum *and* against what is left, and on
   any error consume nothing. Tests: `ByteReader.*`.
3. **Line limit for engine output** (`src/platform/process.cpp`,
   `take_line`): a child that prints without ever sending `'\n'` must not grow
   our buffer forever. Cut the line at `MaxLineLength`, then drop the rest of
   it up to its newline, so its tail cannot be parsed as a fresh `bestmove`.
   Tests: `EngineInput.*` (the `parse_info` bounds are
   already there: read them).
4. **Daemon FEN field** (`src/daemon/protocol.cpp`, `check_fen_field`,
   Linux): reject FENs longer than 128 bytes or containing anything outside
   the FEN alphabet, before the position parser sees them. Tests:
   `ProtocolLimits.*`; then the `fuzz_daemon_protocol.seeds` replay.
5. **`secure_zero`** (`src/security/secrets.cpp`): wipe so the compiler
   cannot remove it. Look at the assembly of a `memset` version at `-O2`
   (Compiler Explorer) to see it vanish.
6. **Reading a secret file** (`read_secret_file`, Linux part): open with
   `O_NOFOLLOW`, `fstat` *the open descriptor* (checking the path and then
   opening it is a race), refuse group/other permission bits and foreign
   owners, read at most `max_size`. Tests: `Secrets.*`.
7. **TLS client context** (`src/security/tls_config.cpp`,
   `harden_client_context`; needs OpenSSL): TLS 1.2 minimum, AEAD ciphers
   only, no compression or renegotiation, load the trust anchors, turn on
   `SSL_VERIFY_PEER`. Tests: `Tls.*`. `chess_server` and `chess_client`
   (track 8) build their contexts with these functions, so track 8's
   `NetTls.SelfSignedCertificateIsRejected` and `NetTls.WrongHostNameIsRejected`
   also fail until steps 7 and 8 are done.
8. **Host name check** (`expect_peer_host`): IP literals against IP SANs,
   names via SNI + `SSL_set1_host` with no partial wildcards. The test
   `Tls.WrongHostNameIsRejected` fails until this is right, even
   though the chain is valid: that is the bug most TLS clients have had.
9. **Crash handler** (`src/security/crash_handler.cpp`, POSIX part): in the
   signal handler only async-signal-safe calls: build the file name in a
   stack buffer, `open`, `write`, `backtrace_symbols_fd`, `close`, then
   re-raise. No `malloc`, no `std::string`, no `printf`. Tests:
   `CrashHandler.*` (they crash a probe program on purpose). On Windows the
   same feature is a minidump, already written: read it.
10. **seccomp-bpf program** (`src/security/sandbox.cpp`, `Sandbox::prepare`,
    Linux): check the architecture, load the syscall number, refuse x32
    numbers, one `JEQ` per allowed call, then the violation action. Tests:
    `Sandbox.ProgramChecksTheArchitectureAndEndsWithAllow`.
11. **Applying the sandbox** (`Sandbox::apply`): parent-death signal,
    optional user + network namespaces, drop every capability (bounding set,
    ambient, `capset`), `no_new_privs`, then the filter, in that order.
    Explain why the filter must be last. Tests: `Sandbox.*` (a probe that
    calls `socket()` dies with `SIGSYS`; `/proc/self/status` shows
    `NoNewPrivs: 1`, `Seccomp: 2`, no capabilities; Stockfish still finds
    the mate).
12. **fork + exec with a hook** (`src/platform/process.cpp`, `fork_exec`):
    `posix_spawn` cannot run our code in the child, so the sandboxed launch
    uses `fork`. Only async-signal-safe calls between `fork` and `execve`;
    report a failing hook or `execve` to the parent through a close-on-exec
    pipe (EOF means the exec worked). Test: `Sandbox.AFailingHookFailsTheSpawn`.
13. **Fuzz** the formats: build with the `linux-clang-fuzz` preset and run
    `fuzz_fen`, `fuzz_pgn` and `fuzz_daemon_protocol` for a few minutes each
    (commands in `fuzz/CMakeLists.txt`). Anything found: minimise, fix, add
    the input to the corpus. Then do Lab 1.

Release engineering (no exercise blocks: read, run, and explain):

14. **Hardened build**: configure with `-DCHESSCPP_HARDEN=ON`, then
    `tools/check-hardening.sh --dir build/<preset>/stage`. Look up what each
    column means. On Windows, `dumpbin /headers` shows the
    `Guard`/`Dynamic base`/`NX compatible` bits.
15. **Reproducible build**: `tools/check-reproducible.sh` (Linux). Read
    the reproducible-builds part of `cmake/ChessBuildOptions.cmake` and say which leak each flag stops.
16. **Release**: read `CHANGELOG.md`, run `tools/release.sh 0.3.0` (a dry
    run), then read `.github/workflows/release.yml` end to end: SBOM
    (`tools/generate-sbom.py`), scanning, keyless signing with cosign, the
    container image (`docker/analyzerd.Dockerfile`, `compose.yaml`).

## Definition of done

- `ctest -L track11` passes on Windows and Linux; on Linux the sandbox tests
  run (not skipped) and `Sandbox.StockfishPlaysInTheSandbox` passes
  with `CHESSCPP_STOCKFISH` set.
- A `-DCHESSCPP_HARDEN=ON` Linux build passes `tools/check-hardening.sh`
  (PIE, full RELRO, NX, stack protector, FORTIFY).
- `tools/check-reproducible.sh` prints `REPRODUCIBLE`.
- Each fuzz target has run for at least 5 minutes under ASan + UBSan with
  no finding (or with the finding fixed and its input in the corpus).
- `chess_analyzerd --engine /usr/games/stockfish --sandbox-engine` analyses
  positions.

## Labs

1. **Fuzz a planted bug.** `labs/track11/framed_decoder.cpp` decodes
   length-prefixed frames and trusts one length too many. Build
   `lab_fuzz_framed_decoder` with the `linux-clang-fuzz` preset, run it on
   `labs/track11/corpus`, and let it find the crash. Read the ASan report:
   which line, read or write, how far past the buffer? Fix it with
   `ByteReader` (`u16be`, `u8`, `bytes`) and fuzz again for a minute. The
   preset needs clang 19. With clang 18, see `docs/labs/track11.md` for
   the flags that work around its `std::expected` gap.
2. **Watch the sandbox work.** Run the probe under the sandbox with
   `strace -f` and find the `socket()` call that the kernel killed
   (`SIGSYS`, `si_syscall`). Then switch the policy to
   `SeccompViolation::Errno` and see `EPERM` instead. Which is better for a
   production daemon, and why?
3. **What hardening buys.** Build `labs/track02`'s crash program (or write a
   10-line stack buffer overflow) with and without `CHESSCPP_HARDEN`. Compare
   what happens (`*** stack smashing detected ***`, or a `_FORTIFY_SOURCE`
   abort) and what `check-hardening.sh` reports.
4. **Break reproducibility.** Add `__DATE__` or `__FILE__` to a source file
   of the daemon, run `tools/check-reproducible.sh`, see which file differs
   and why; undo it.

Write a short note on each in `docs/labs/track11.md`.

## Interview questions this track answers

- Walk me through a threat model of a service you built. What did STRIDE
  find that you would have missed?
- How do you check `a + b` for overflow in C++ without undefined behaviour?
- A message has a 4-byte length field. List everything a parser must check.
- Why might `memset` not clear a password, and what do you use instead?
- What does seccomp do, and how is it different from dropping capabilities
  or running in a namespace? Why does it need `no_new_privs`?
- What does a TLS client have to verify, and which part do libraries often
  leave to you?
- What can you safely do in a signal handler?
- What do PIE, RELRO, stack protectors, `_FORTIFY_SOURCE` and CFG each
  protect against?
- Why would two builds of the same commit differ, and why does it matter?
- What is an SBOM for? How does keyless signing prove where a binary came
  from without a private key?

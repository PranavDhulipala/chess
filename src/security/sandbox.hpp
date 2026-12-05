#pragma once
// A sandbox for child processes we don't trust: the chess engine.
//
// The engine is a large C++ program that parses text we send it and (for
// some engines) network-downloaded neural-network files. If it is ever
// compromised, it should not be able to open a socket, ptrace us, mount
// things, load kernel modules or gain privileges. On Linux, in the child,
// between fork() and exec() (see ChildProcess::spawn with SpawnOptions):
//
//   1. PR_SET_PDEATHSIG    die with the parent (no orphaned engines)
//   2. namespaces          optional: a new user + network namespace (no
//                          network interfaces at all except a downed "lo")
//   3. capabilities        drop the bounding set, clear effective/permitted/
//                          inheritable/ambient: no privileges, even as root
//   4. no_new_privs        exec can never gain privileges again (setuid
//                          binaries, file capabilities); required for 5
//   5. seccomp-bpf         a system-call allowlist: everything a UCI engine
//                          needs (memory, threads, files, time), nothing
//                          else. Anything else kills the process (SIGSYS) or
//                          fails with EPERM, as the policy says.
//
// Hand-written BPF, no libseccomp needed. prepare() builds the filter in the
// parent (it allocates); apply() runs in the child and only makes system
// calls, so it is async-signal-safe, as code between fork and exec must be.
//
// Not Linux: prepare() returns an error ("sandboxing is implemented on Linux
// only"). The Windows equivalents (AppContainer, job objects, restricted
// tokens) are described in docs/security/threat-model.md.

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace chess::security {

enum class SeccompViolation {
    Kill,   // SECCOMP_RET_KILL_PROCESS: the whole process dies with SIGSYS
    Errno,  // SECCOMP_RET_ERRNO(EPERM): the call fails, the process lives on
};

struct SandboxPolicy {
    bool die_with_parent = true;
    bool new_namespaces = false;     // user + network namespace (needs unprivileged user namespaces)
    bool drop_capabilities = true;
    bool no_new_privs = true;
    bool seccomp = true;
    SeccompViolation on_violation = SeccompViolation::Kill;
};

// One classic-BPF instruction, laid out exactly like Linux's struct sock_filter.
struct BpfInstruction {
    std::uint16_t code;
    std::uint8_t jt;
    std::uint8_t jf;
    std::uint32_t k;
};

class Sandbox {
public:
    // Builds the seccomp program. Call in the parent, before fork().
    static std::expected<Sandbox, std::string> prepare(const SandboxPolicy& policy);

    // Applies the policy to the calling process. Async-signal-safe. Returns 0
    // or the errno of the step that failed.
    int apply() const noexcept;

    // For ChildProcess SpawnOptions::before_exec (context = const Sandbox*).
    static int apply_in_child(const void* sandbox) noexcept {
        return static_cast<const Sandbox*>(sandbox)->apply();
    }

    const SandboxPolicy& policy() const { return policy_; }
    const std::vector<BpfInstruction>& program() const { return program_; }

    // The system calls the filter allows, by name (for docs and tests).
    static std::vector<std::string_view> allowed_syscalls();

private:
    explicit Sandbox(const SandboxPolicy& policy) : policy_(policy) {}
    SandboxPolicy policy_;
    std::vector<BpfInstruction> program_;
};

// True if this platform can sandbox at all (Linux with seccomp).
bool sandbox_supported();

}  // namespace chess::security

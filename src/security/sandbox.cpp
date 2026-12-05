#include "security/sandbox.hpp"

#ifdef __linux__
#include <linux/audit.h>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <iterator>
#endif

namespace chess::security {

#ifdef __linux__

namespace {

struct Syscall {
    long nr;
    std::string_view name;
};

// What a UCI engine (and the C/C++ runtime and dynamic loader under it)
// needs: found with `strace -f -c stockfish`, plus the obvious relatives
// (e.g. clock_nanosleep next to nanosleep). Missing on purpose: socket and
// friends, ptrace, kill/tgkill (it could signal *us*), mount, unshare,
// setns, bpf, perf_event_open, keyctl, process_vm_*, *_module, reboot...
// Some names exist only on some architectures, hence the #ifdefs.
constexpr Syscall Allowed[] = {
    // I/O on descriptors we gave it (stdin/stdout) and files it opens
    {__NR_read, "read"}, {__NR_write, "write"}, {__NR_readv, "readv"}, {__NR_writev, "writev"},
    {__NR_pread64, "pread64"}, {__NR_lseek, "lseek"}, {__NR_close, "close"},
    {__NR_openat, "openat"},
#ifdef __NR_open
    {__NR_open, "open"},
#endif
    {__NR_fstat, "fstat"}, {__NR_newfstatat, "newfstatat"}, {__NR_statx, "statx"},
#ifdef __NR_stat
    {__NR_stat, "stat"}, {__NR_lstat, "lstat"},
#endif
#ifdef __NR_access
    {__NR_access, "access"},
#endif
    {__NR_faccessat, "faccessat"},
#ifdef __NR_faccessat2
    {__NR_faccessat2, "faccessat2"},
#endif
#ifdef __NR_readlink
    {__NR_readlink, "readlink"},
#endif
    {__NR_readlinkat, "readlinkat"}, {__NR_getcwd, "getcwd"}, {__NR_getdents64, "getdents64"},
    {__NR_fcntl, "fcntl"}, {__NR_ioctl, "ioctl"}, {__NR_dup, "dup"}, {__NR_dup3, "dup3"},
#ifdef __NR_dup2
    {__NR_dup2, "dup2"},
#endif
    {__NR_pipe2, "pipe2"},
#ifdef __NR_poll
    {__NR_poll, "poll"}, {__NR_select, "select"},
#endif
    {__NR_ppoll, "ppoll"}, {__NR_pselect6, "pselect6"},
    // memory
    {__NR_mmap, "mmap"}, {__NR_munmap, "munmap"}, {__NR_mprotect, "mprotect"}, {__NR_mremap, "mremap"},
    {__NR_madvise, "madvise"}, {__NR_brk, "brk"},
    // threads
    {__NR_clone, "clone"},
#ifdef __NR_clone3
    {__NR_clone3, "clone3"},
#endif
    {__NR_futex, "futex"}, {__NR_set_robust_list, "set_robust_list"}, {__NR_get_robust_list, "get_robust_list"},
#ifdef __NR_rseq
    {__NR_rseq, "rseq"},
#endif
    {__NR_set_tid_address, "set_tid_address"}, {__NR_membarrier, "membarrier"},
    {__NR_sched_getaffinity, "sched_getaffinity"}, {__NR_sched_setaffinity, "sched_setaffinity"},
    {__NR_sched_yield, "sched_yield"}, {__NR_sched_getparam, "sched_getparam"},
    {__NR_sched_getscheduler, "sched_getscheduler"},
    {__NR_exit, "exit"}, {__NR_exit_group, "exit_group"},
    // signals (its own)
    {__NR_rt_sigaction, "rt_sigaction"}, {__NR_rt_sigprocmask, "rt_sigprocmask"},
    {__NR_rt_sigreturn, "rt_sigreturn"}, {__NR_sigaltstack, "sigaltstack"},
    // time
    {__NR_nanosleep, "nanosleep"}, {__NR_clock_nanosleep, "clock_nanosleep"},
    {__NR_clock_gettime, "clock_gettime"}, {__NR_clock_getres, "clock_getres"},
    {__NR_gettimeofday, "gettimeofday"},
#ifdef __NR_time
    {__NR_time, "time"},
#endif
    // process information and start-up
    {__NR_getpid, "getpid"}, {__NR_gettid, "gettid"}, {__NR_getppid, "getppid"},
    {__NR_getuid, "getuid"}, {__NR_geteuid, "geteuid"}, {__NR_getgid, "getgid"}, {__NR_getegid, "getegid"},
    {__NR_uname, "uname"}, {__NR_sysinfo, "sysinfo"}, {__NR_prlimit64, "prlimit64"},
#ifdef __NR_getrlimit
    {__NR_getrlimit, "getrlimit"},
#endif
    {__NR_getrusage, "getrusage"}, {__NR_times, "times"}, {__NR_getrandom, "getrandom"},
#ifdef __NR_arch_prctl
    {__NR_arch_prctl, "arch_prctl"},
#endif
    // The filter is installed *before* exec, so exec itself must be allowed.
    // no_new_privs makes sure it can never gain privileges by exec'ing.
    {__NR_execve, "execve"},
};

#if defined(__x86_64__)
constexpr std::uint32_t Arch = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
constexpr std::uint32_t Arch = AUDIT_ARCH_AARCH64;
#else
#error "seccomp sandbox: add this architecture's AUDIT_ARCH_ constant"
#endif

constexpr BpfInstruction stmt(std::uint16_t code, std::uint32_t k) { return {code, 0, 0, k}; }
constexpr BpfInstruction jump(std::uint16_t code, std::uint32_t k, std::uint8_t jt, std::uint8_t jf) { return {code, jt, jf, k}; }

static_assert(sizeof(BpfInstruction) == sizeof(sock_filter));
static_assert(offsetof(BpfInstruction, k) == offsetof(sock_filter, k));

}  // namespace

std::expected<Sandbox, std::string> Sandbox::prepare(const SandboxPolicy& policy) {
    Sandbox sandbox(policy);
    if (!policy.seccomp) return sandbox;

    // BEGIN SOLUTION(track11): Build the seccomp-bpf program: check the architecture (kill if wrong), load the syscall number, reject x32 numbers, one JEQ per allowed syscall jumping to ALLOW, then the violation action, then ALLOW.
    auto& p = sandbox.program_;
    const std::uint32_t violation = policy.on_violation == SeccompViolation::Kill
        ? SECCOMP_RET_KILL_PROCESS
        : SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA);

    // A syscall number means different things on different ABIs: check the
    // architecture first, or a 32-bit int 0x80 call could slip past the list.
    p.push_back(stmt(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)));
    p.push_back(jump(BPF_JMP | BPF_JEQ | BPF_K, Arch, 1, 0));
    p.push_back(stmt(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    p.push_back(stmt(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)));
#if defined(__x86_64__)
    // x32 system calls share the x86_64 arch value but have bit 30 set.
    p.push_back(jump(BPF_JMP | BPF_JGE | BPF_K, 0x40000000u, 0, 1));
    p.push_back(stmt(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
#endif
    // One comparison per allowed call; a match jumps over the rest to ALLOW.
    // Jump offsets are 8 bits: at most 255 entries in one run.
    constexpr std::size_t n = std::size(Allowed);
    static_assert(n < 255);
    for (std::size_t i = 0; i < n; ++i)
        p.push_back(jump(BPF_JMP | BPF_JEQ | BPF_K, static_cast<std::uint32_t>(Allowed[i].nr), static_cast<std::uint8_t>(n - i), 0));
    p.push_back(stmt(BPF_RET | BPF_K, violation));
    p.push_back(stmt(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    // STUB return std::unexpected("Sandbox::prepare: the seccomp program is not written yet");
    // END SOLUTION
    return sandbox;
}

int Sandbox::apply() const noexcept {
    // Only system calls from here on: we may be between fork() and exec() in
    // a multi-threaded program, where malloc or a lock could deadlock.
    // BEGIN SOLUTION(track11): In order: parent-death signal, optional user+network namespace, drop all capabilities (bounding set, ambient, capset), no_new_privs, then install the seccomp filter. Return the errno of a failing step.
    if (policy_.die_with_parent && prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0) != 0) return errno;

    // Namespaces before dropping capabilities: in the new user namespace we
    // briefly hold every capability (inside it only), then drop them all.
    if (policy_.new_namespaces && unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0) return errno;

    if (policy_.drop_capabilities) {
        // The bounding set limits what exec can ever grant (matters for root).
        // Dropping needs CAP_SETPCAP; without it we have nothing to drop anyway.
        for (int cap = 0; cap <= 63; ++cap) {
            if (prctl(PR_CAPBSET_DROP, cap, 0, 0, 0) != 0 && errno != EINVAL && errno != EPERM) return errno;
        }
        if (prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0) != 0 && errno != EINVAL) return errno;
        __user_cap_header_struct header{_LINUX_CAPABILITY_VERSION_3, 0};
        __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3] = {};
        if (syscall(SYS_capset, &header, data) != 0) return errno;
    }

    // Required for an unprivileged process to install a seccomp filter.
    if ((policy_.no_new_privs || policy_.seccomp) && prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return errno;

    if (policy_.seccomp) {
        sock_fprog prog{};
        prog.len = static_cast<unsigned short>(program_.size());
        prog.filter = reinterpret_cast<sock_filter*>(const_cast<BpfInstruction*>(program_.data()));
        if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0, 0) != 0) return errno;
    }
    return 0;
    // STUB return ENOSYS;
    // END SOLUTION
}

std::vector<std::string_view> Sandbox::allowed_syscalls() {
    std::vector<std::string_view> names;
    for (const auto& s : Allowed) names.push_back(s.name);
    return names;
}

bool sandbox_supported() { return true; }

#else  // not Linux

std::expected<Sandbox, std::string> Sandbox::prepare(const SandboxPolicy&) {
    return std::unexpected("sandboxing is implemented on Linux only");
}
int Sandbox::apply() const noexcept { return 38; /* ENOSYS */ }
std::vector<std::string_view> Sandbox::allowed_syscalls() { return {}; }
bool sandbox_supported() { return false; }

#endif

}  // namespace chess::security

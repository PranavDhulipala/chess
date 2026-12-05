#pragma once
// Looking at processes through /proc, and resource limits.
//
// /proc is the kernel's live view of every process as text files:
//   /proc/<pid>/status        VmRSS, Threads, SigBlk, ... (human-readable)
//   /proc/<pid>/stat          one line: pid (comm) state ppid ...
//   /proc/<pid>/fd/<n>        symlinks to what each descriptor refers to
//   /proc/<pid>/fdinfo/<n>    pos, flags (octal; includes O_CLOEXEC), ...
//   /proc/<pid>/limits        the rlimits
// `pid` 0 below means "this process" (/proc/self).

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <sys/types.h>

namespace chess::daemon {

struct ProcStatus {
    long rss_kb = 0;  // resident memory
    int threads = 0;
};
std::optional<ProcStatus> read_proc_status(pid_t pid = 0);

struct FdInfo {
    int fd = -1;
    std::string target;    // "socket:[1234]", "/usr/share/chesscpp/book.bin", "anon_inode:[eventfd]"
    bool cloexec = false;  // from the "flags:" line of fdinfo
};
// Every open descriptor of the process, sorted by number.
std::vector<FdInfo> list_fds(pid_t pid = 0);

// The pids whose parent is `parent` (scans /proc/*/stat).
std::vector<pid_t> child_pids(pid_t parent);

struct FileLimit {
    std::uint64_t soft = 0;
    std::uint64_t hard = 0;
};
// Raises the soft RLIMIT_NOFILE to the hard limit (the soft default, 1024,
// is a relic of select()'s FD_SETSIZE; epoll has no such limit). Returns the
// limit now in force.
FileLimit raise_file_limit();
// Allows (or forbids) core dumps by setting RLIMIT_CORE's soft limit.
void allow_core_dumps(bool allow);

}  // namespace chess::daemon

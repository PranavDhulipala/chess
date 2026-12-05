#include "daemon/proc.hpp"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string_view>

#include <fcntl.h>
#include <sys/resource.h>

namespace chess::daemon {

namespace fs = std::filesystem;

namespace {

fs::path proc_dir(pid_t pid) { return pid == 0 ? fs::path("/proc/self") : fs::path("/proc") / std::to_string(pid); }

template <typename T>
std::optional<T> to_number(std::string_view s, int base = 10) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    T v{};
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v, base);
    if (ec != std::errc{} || p == s.data()) return std::nullopt;
    return v;
}

}  // namespace

std::optional<ProcStatus> read_proc_status(pid_t pid) {
    std::ifstream in(proc_dir(pid) / "status");
    if (!in) return std::nullopt;
    ProcStatus st;
    std::string line;
    while (std::getline(in, line)) {
        const std::string_view l(line);
        if (l.starts_with("VmRSS:")) st.rss_kb = to_number<long>(l.substr(6)).value_or(0);
        else if (l.starts_with("Threads:")) st.threads = to_number<int>(l.substr(8)).value_or(0);
    }
    return st;
}

std::vector<FdInfo> list_fds(pid_t pid) {
    std::vector<FdInfo> fds;
    // BEGIN SOLUTION(track6): For each entry of /proc/<pid>/fd: read the symlink target, and parse the octal "flags:" line of /proc/<pid>/fdinfo/<n> for O_CLOEXEC.
    const fs::path dir = proc_dir(pid);
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir / "fd", ec)) {
        const auto fd = to_number<int>(entry.path().filename().string());
        if (!fd) continue;
        FdInfo info;
        info.fd = *fd;
        std::error_code link_ec;
        info.target = fs::read_symlink(entry.path(), link_ec).string();
        // fdinfo's "flags:" are the open-file flags in octal, *plus* O_CLOEXEC
        // if the descriptor has FD_CLOEXEC (the kernel folds it in for us).
        std::ifstream in(dir / "fdinfo" / std::to_string(*fd));
        std::string line;
        while (std::getline(in, line)) {
            if (line.starts_with("flags:")) {
                const auto flags = to_number<unsigned>(std::string_view(line).substr(6), 8);
                info.cloexec = flags && (*flags & O_CLOEXEC) != 0;
                break;
            }
        }
        fds.push_back(std::move(info));
    }
    // (The directory_iterator's own fd shows up while we iterate; it's closed now.)
    std::erase_if(fds, [&](const FdInfo& f) { return pid == 0 && fcntl(f.fd, F_GETFD) < 0; });
    std::ranges::sort(fds, {}, &FdInfo::fd);
    // STUB (void)pid;
    // END SOLUTION
    return fds;
}

std::vector<pid_t> child_pids(pid_t parent) {
    std::vector<pid_t> children;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/proc", ec)) {
        const auto pid = to_number<pid_t>(entry.path().filename().string());
        if (!pid) continue;
        std::ifstream in(entry.path() / "stat");
        std::string stat;
        if (!std::getline(in, stat)) continue;  // the process may have just exited
        // "pid (comm) state ppid ...": comm may contain spaces and ')' itself,
        // so parse from the *last* ')'.
        const auto close = stat.rfind(')');
        if (close == std::string::npos) continue;
        std::istringstream rest(stat.substr(close + 1));
        std::string state;
        pid_t ppid = 0;
        if (rest >> state >> ppid && ppid == parent) children.push_back(*pid);
    }
    std::ranges::sort(children);
    return children;
}

FileLimit raise_file_limit() {
    rlimit rl{};
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < rl.rlim_max) {
        rl.rlim_cur = rl.rlim_max;  // an unprivileged process may raise soft up to hard
        setrlimit(RLIMIT_NOFILE, &rl);
        getrlimit(RLIMIT_NOFILE, &rl);
    }
    return {static_cast<std::uint64_t>(rl.rlim_cur), static_cast<std::uint64_t>(rl.rlim_max)};
}

void allow_core_dumps(bool allow) {
    rlimit rl{};
    if (getrlimit(RLIMIT_CORE, &rl) != 0) return;
    rl.rlim_cur = allow ? rl.rlim_max : 0;
    setrlimit(RLIMIT_CORE, &rl);
}

}  // namespace chess::daemon

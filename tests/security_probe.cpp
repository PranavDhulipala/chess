// A child program for the track 11 tests. Each mode does one thing and
// prints what happened, so a test can run it (sandboxed or not) and check.
//
//   security_probe hello          prints "hello"
//   security_probe socket         tries socket(AF_INET): "socket ok" / "socket denied errno=N"
//   security_probe status         prints NoNewPrivs/Seccomp/CapEff/CapBnd from /proc/self/status
//   security_probe netdev         prints "interfaces N" (network interfaces visible)
//   security_probe crash DIR      installs the crash handler (reports into DIR), then crashes
//   security_probe longline N     prints a line of N 'x', then "after"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

#include "security/crash_handler.hpp"

#ifdef __linux__
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

[[maybe_unused]] void print_status() {
    std::ifstream in("/proc/self/status");
    std::string line;
    while (std::getline(in, line)) {
        for (const std::string_view key : {"NoNewPrivs:", "Seccomp:", "CapEff:", "CapBnd:", "CapPrm:"}) {
            if (line.starts_with(key)) std::cout << line << "\n";
        }
    }
}

int crash_now(const char* dir) {
    if (auto ok = chess::security::install_crash_handler(dir, "probe-1.0"); !ok) {
        std::cout << "install failed: " << ok.error() << std::endl;
        return 2;
    }
    std::cout << "crashing" << std::endl;
    volatile int* p = nullptr;
    *p = 42;  // SIGSEGV / access violation
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "hello";
    if (mode == "hello") {
        std::cout << "hello" << std::endl;
        return 0;
    }
    if (mode == "crash" && argc > 2) return crash_now(argv[2]);
    if (mode == "longline" && argc > 2) {
        const std::string big(static_cast<std::size_t>(std::atol(argv[2])), 'x');
        std::cout << big << "\nafter" << std::endl;
        return 0;
    }
#ifdef __linux__
    if (mode == "socket") {
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd >= 0) {
            std::cout << "socket ok" << std::endl;
            ::close(fd);
        } else {
            std::cout << "socket denied errno=" << errno << std::endl;
        }
        return 0;
    }
    if (mode == "status") {
        print_status();
        std::cout.flush();
        return 0;
    }
    if (mode == "netdev") {
        std::ifstream in("/proc/net/dev");
        std::string line;
        int lines = 0;
        while (std::getline(in, line)) ++lines;
        std::cout << "interfaces " << (lines - 2) << std::endl;  // two header lines
        return 0;
    }
#endif
    std::cerr << "unknown mode\n";
    return 2;
}

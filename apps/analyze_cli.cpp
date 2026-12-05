// chess_analyze: command-line client for chess_analyzerd.
//
//   chess_analyze [--socket PATH] [--timeout MS] REQUEST...   one request, e.g.
//       chess_analyze analyze movetime=500 rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1
//   chess_analyze [--socket PATH] < requests.txt              many requests (pipelined)
//   chess_analyze                                             interactive, on a terminal
//
// Exit status: 0 if every reply was "ok ...", 1 if any was "err ...",
// 2 if the daemon could not be reached.

#include <charconv>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "daemon/fd.hpp"
#include "daemon/protocol.hpp"

using namespace chess::daemon;

namespace {

int connect_to(const std::string& path, int timeout_ms) {
    sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) {
        std::cerr << "chess_analyze: socket path too long\n";
        return -1;
    }
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    UniqueFd fd(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    if (!fd || connect(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::cerr << "chess_analyze: " << errno_message(path) << " (is chess_analyzerd running?)\n";
        return -1;
    }
    // Don't wait forever for a reply.
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd.release();
}

bool send_all(int fd, std::string_view data) {
    while (!data.empty()) {
        const ssize_t n = send(fd, data.data(), data.size(), MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
}

// Reads one line; false at EOF, error or timeout.
bool read_line(int fd, std::string& buffer, std::string& line) {
    for (;;) {
        if (const auto nl = buffer.find('\n'); nl != std::string::npos) {
            line = buffer.substr(0, nl);
            buffer.erase(0, nl + 1);
            return true;
        }
        char chunk[4096];
        const ssize_t n = read(fd, chunk, sizeof(chunk));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) std::cerr << "chess_analyze: timed out waiting for a reply\n";
            return false;
        }
        buffer.append(chunk, static_cast<std::size_t>(n));
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string socket_path = default_client_socket_path();
    int timeout_ms = 70'000;
    std::string request;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (request.empty() && a == "--socket" && i + 1 < argc) {
            socket_path = argv[++i];
        } else if (request.empty() && a == "--timeout" && i + 1 < argc) {
            const std::string_view v = argv[++i];
            std::from_chars(v.data(), v.data() + v.size(), timeout_ms);
        } else if (request.empty() && (a == "--help" || a == "-h")) {
            std::cout << "usage: chess_analyze [--socket PATH] [--timeout MS] [REQUEST...]\n"
                         "requests: ping | analyze [movetime=MS] [multipv=N] FEN | book FEN | eval FEN |\n"
                         "          annotate MOVE FEN | stats | quit\n";
            return 0;
        } else {
            if (!request.empty()) request += ' ';
            request += a;
        }
    }

    const int fd = connect_to(socket_path, timeout_ms);
    if (fd < 0) return 2;
    UniqueFd owner(fd);
    int status = 0;
    std::string buffer, line;
    auto print_reply = [&] {
        if (!read_line(fd, buffer, line)) return false;
        std::cout << line << '\n' << std::flush;
        if (!line.starts_with("ok")) status = 1;
        return true;
    };

    if (!request.empty()) {  // one request from the command line
        if (!send_all(fd, request + "\n")) return 2;
        return print_reply() ? status : 2;
    }
    if (isatty(STDIN_FILENO)) {  // interactive: one at a time
        std::string input;
        while (std::cout << "> " << std::flush, std::getline(std::cin, input)) {
            if (input.empty()) continue;
            if (!send_all(fd, input + "\n") || !print_reply()) return 2;
            if (input == "quit") break;
        }
        return status;
    }
    // Batch: send everything, say we're done (half-close), then read every reply.
    std::string all, input;
    while (std::getline(std::cin, input)) {
        if (!input.empty()) all += input + "\n";
    }
    if (!send_all(fd, all)) return 2;
    shutdown(fd, SHUT_WR);  // the server answers, then closes
    while (print_reply()) {
    }
    return status;
}

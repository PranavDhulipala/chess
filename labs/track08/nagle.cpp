// Track 8 lab: Nagle's algorithm meets delayed ACK.
//
// The client sends each request as two small writes (a 4-byte header, then a
// 4-byte body: "write, write, read") and waits for the 8-byte reply. With
// Nagle on, the second write waits until the first one is ACKed. The server
// delays that ACK because it hopes to piggyback it on a reply, but it can't
// reply until it has the body. Stall: about 40 ms per request on Linux.
// TCP_NODELAY (or one combined write) removes it.
//
//   lab_nagle [rounds]
//
// See docs/labs/track08.md for what to look at.

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include <asio/connect.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/read.hpp>
#include <asio/write.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using asio::ip::tcp;
using Clock = std::chrono::steady_clock;

namespace {

// Echo server: read 8 bytes, write 8 bytes, until the client closes.
void serve(tcp::acceptor& acceptor) {
    tcp::socket s = acceptor.accept();
    s.set_option(tcp::no_delay(true));  // the server's own reply is one write either way
    std::array<char, 8> buf{};
    std::error_code ec;
    while (asio::read(s, asio::buffer(buf), ec) == buf.size()) asio::write(s, asio::buffer(buf), ec);
}

struct Result {
    double median_us;
    double max_us;
    double total_ms;
};

Result run(asio::io_context& io, bool no_delay, bool one_write, int rounds) {
    tcp::acceptor acceptor(io, {asio::ip::make_address("127.0.0.1"), 0});
    std::thread server([&] { serve(acceptor); });
    tcp::socket c(io);
    c.connect(acceptor.local_endpoint());
    c.set_option(tcp::no_delay(no_delay));
    std::vector<double> us;
    std::array<char, 8> reply{};
    const auto start = Clock::now();
    for (int i = 0; i < rounds; ++i) {
        const auto t0 = Clock::now();
        if (one_write) {
            asio::write(c, asio::buffer("HEADBODY", 8));
        } else {
            asio::write(c, asio::buffer("HEAD", 4));  // e.g. a length prefix...
            asio::write(c, asio::buffer("BODY", 4));  // ...then the payload
        }
        asio::read(c, asio::buffer(reply));
        us.push_back(std::chrono::duration<double, std::micro>(Clock::now() - t0).count());
    }
    const double total = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    c.close();
    server.join();
    std::sort(us.begin(), us.end());
    return {us[us.size() / 2], us.back(), total};
}

}  // namespace

int main(int argc, char** argv) {
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 50;
    asio::io_context io;
    std::printf("%d request/response rounds of 8 bytes over loopback\n\n", rounds);
    std::printf("%-34s %12s %12s %10s\n", "client", "median (us)", "max (us)", "total (ms)");
    struct Case {
        const char* name;
        bool no_delay;
        bool one_write;
    };
    for (const Case& k : {Case{"Nagle on,  two writes", false, false}, Case{"TCP_NODELAY, two writes", true, false},
                          Case{"Nagle on,  one write", false, true}}) {
        const Result r = run(io, k.no_delay, k.one_write, rounds);
        std::printf("%-34s %12.0f %12.0f %10.1f\n", k.name, r.median_us, r.max_us, r.total_ms);
    }
}

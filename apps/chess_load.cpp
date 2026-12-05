// chess_load: a load generator for chess_server (track 12, docs/labs/track12-ops.md).
//
//   chess_load [--host H] [--port P] [--games N] [--duration S] [--moves M]
//              [--think-ms T] [--ramp-ms R] [--json]
//
// Runs N games at the same time, each between two clients of its own (two
// TCP connections), for S seconds: every game plays up to M random legal
// moves, then resigns, and the thread starts a new game. It measures, for
// every move:
//   move latency  request sent -> MoveOk received by the mover;
//   push latency  request sent -> MovePlayed received by the opponent
//                 (what the other player waits for);
// and prints the throughput (moves/s, games/s), the percentiles and the
// errors. Run it with growing N to find the saturation point: the N where
// moves/s stops growing and p99 shoots up.
//
// Users are created on the fly (load<run>_<n>w / ...b); the server's
// password hashing is deliberately slow, and each connection is rate limited
// (--rate-per-second, default 50), so start the server with a low
// --pbkdf2-iterations and a high --rate-per-second for load tests
// (a capacity test should not measure the rate limiter).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <format>
#include <iostream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "core/notation.hpp"
#include "core/position.hpp"
#include "net/client.hpp"
#include "ops/log.hpp"
#include "ops/stats.hpp"

using namespace chess;
using namespace chess::net;
using Clock = std::chrono::steady_clock;

namespace {

struct LoadOptions {
    std::string host = "127.0.0.1";
    std::string port = "7878";
    int games = 8;
    double duration_s = 10;
    int moves = 40;
    int think_ms = 0;
    int ramp_ms = 0;  // spread the game starts over this long
    bool json = false;
};

struct Totals {
    std::mutex mutex;
    std::vector<double> move_ms;
    std::vector<double> push_ms;
    std::uint64_t games_finished = 0;
    std::uint64_t moves = 0;
    std::uint64_t errors = 0;
    std::vector<std::string> first_errors;  // a few examples

    void error(const std::string& what) {
        std::lock_guard lock(mutex);
        ++errors;
        if (first_errors.size() < 5) first_errors.push_back(what);
    }
};

std::string describe(const ClientError& e) {
    return std::format("{}: {}{}", to_string(e.kind), e.message,
                       e.kind == ClientErrorKind::Server ? std::format(" ({})", to_string(e.code)) : "");
}

// One game slot: two clients, playing games until the deadline.
void run_slot(const LoadOptions& o, const std::string& run, int slot, Clock::time_point deadline, Totals& totals) {
    ClientOptions co;
    co.host = o.host;
    co.port = o.port;
    co.client_name = "chess_load";
    co.request_timeout = std::chrono::seconds(10);
    auto white = ChessClient::connect(co);
    auto black = ChessClient::connect(co);
    if (!white || !black) {
        totals.error("connect: " + describe(!white ? white.error() : black.error()));
        return;
    }
    ChessClient& w = **white;
    ChessClient& b = **black;
    const std::string wname = std::format("load{}_{}w", run, slot);
    const std::string bname = std::format("load{}_{}b", run, slot);
    const std::string password = "load-test-password";
    for (auto [c, name] : {std::pair{&w, wname}, std::pair{&b, bname}}) {
        if (auto r = c->register_user(name, password); !r && r.error().code != ErrorCode::UserExists) {
            totals.error("register: " + describe(r.error()));
            return;
        }
        if (auto r = c->login(name, password); !r) {
            totals.error("login: " + describe(r.error()));
            return;
        }
    }

    std::mt19937 rng(static_cast<std::uint32_t>(slot) * 7919u + 17u);
    std::vector<double> move_ms, push_ms;
    std::uint64_t games = 0, moves = 0;
    while (Clock::now() < deadline) {
        // w challenges b, b accepts by challenging back; the challenger is White.
        if (auto r = w.challenge(bname); !r) {
            totals.error("challenge: " + describe(r.error()));
            break;
        }
        if (auto r = b.challenge(wname); !r) {
            totals.error("accept: " + describe(r.error()));
            break;
        }
        const auto ws = w.wait_for<GameState>(std::chrono::seconds(10));
        const auto bs = b.wait_for<GameState>(std::chrono::seconds(10));
        if (!ws || !bs) {
            totals.error("no GameState");
            break;
        }
        const GameNo id = ws->game_id;
        std::string fen = ws->fen;
        bool over = false;    // the game ended on the board
        bool failed = false;  // a request failed: resign this game, start the next
        for (int ply = 0; ply < o.moves && !over && !failed && Clock::now() < deadline; ++ply) {
            ChessClient& mover = ply % 2 == 0 ? w : b;
            ChessClient& other = ply % 2 == 0 ? b : w;
            const auto pos = Position::from_fen(fen);
            if (!pos) break;
            const auto legal = pos->legal_moves();
            if (legal.empty()) break;
            const auto uci = to_uci(legal[rng() % legal.size()]);

            const auto t0 = Clock::now();
            auto ok = mover.move(id, uci);
            const auto t1 = Clock::now();
            if (!ok) {
                totals.error("move: " + describe(ok.error()));
                failed = true;
                break;
            }
            move_ms.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
            const auto pushed = other.wait_for<MovePlayed>(std::chrono::seconds(10));
            const auto t2 = Clock::now();
            (void)mover.wait_for<MovePlayed>(std::chrono::seconds(10));  // our own echo
            if (!pushed) {
                totals.error("no MovePlayed for the opponent");
                failed = true;
                break;
            }
            push_ms.push_back(std::chrono::duration<double, std::milli>(t2 - t0).count());
            ++moves;
            fen = ok->fen;
            over = pushed->result != "*";
            if (o.think_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(o.think_ms));
        }
        if (!over) {  // also after an error: otherwise both sides wait for a GameOver that never comes
            if (auto r = w.resign(id); !r && r.error().code != ErrorCode::GameIsOver) totals.error("resign: " + describe(r.error()));
        }
        (void)w.wait_for<GameOver>(std::chrono::seconds(10));
        (void)b.wait_for<GameOver>(std::chrono::seconds(10));
        // Throw away whatever else is queued (MovePlayed of the final move...).
        while (w.next_event(std::chrono::milliseconds(0))) {}
        while (b.next_event(std::chrono::milliseconds(0))) {}
        ++games;
    }

    std::lock_guard lock(totals.mutex);
    totals.move_ms.insert(totals.move_ms.end(), move_ms.begin(), move_ms.end());
    totals.push_ms.insert(totals.push_ms.end(), push_ms.begin(), push_ms.end());
    totals.games_finished += games;
    totals.moves += moves;
}

int usage() {
    std::cerr << "usage: chess_load [--host H] [--port P] [--games N] [--duration S] [--moves M]\n"
                 "                  [--think-ms T] [--ramp-ms R] [--json]\n";
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    LoadOptions o;
    const std::vector<std::string> args(argv + 1, argv + argc);
    try {
        for (std::size_t i = 0; i < args.size(); ++i) {
            const auto& a = args[i];
            const auto value = [&]() -> const std::string& {
                if (i + 1 >= args.size()) throw std::invalid_argument(a + " needs a value");
                return args[++i];
            };
            if (a == "--host") o.host = value();
            else if (a == "--port") o.port = value();
            else if (a == "--games") o.games = std::stoi(value());
            else if (a == "--duration") o.duration_s = std::stod(value());
            else if (a == "--moves") o.moves = std::stoi(value());
            else if (a == "--think-ms") o.think_ms = std::stoi(value());
            else if (a == "--ramp-ms") o.ramp_ms = std::stoi(value());
            else if (a == "--json") o.json = true;
            else return usage();
        }
    } catch (const std::exception& e) {
        std::cerr << "chess_load: " << e.what() << "\n";
        return usage();
    }
    if (o.games < 1 || o.duration_s <= 0 || o.moves < 1) return usage();

    const std::string run = chess::ops::random_id(3);
    Totals totals;
    const auto start = Clock::now();
    const auto deadline = start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(o.duration_s));
    {
        std::vector<std::jthread> slots;
        for (int i = 0; i < o.games; ++i) {
            if (o.ramp_ms > 0 && i > 0) std::this_thread::sleep_for(std::chrono::milliseconds(o.ramp_ms / o.games));
            slots.emplace_back([&, i] { run_slot(o, run, i, deadline, totals); });
        }
    }
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();

    const auto mv = chess::ops::summarize(totals.move_ms);
    const auto push = chess::ops::summarize(totals.push_ms);
    const double moves_per_s = static_cast<double>(totals.moves) / elapsed;
    const double games_per_s = static_cast<double>(totals.games_finished) / elapsed;
    if (o.json) {
        std::cout << std::format(
            "{{\"games\":{},\"elapsed_s\":{:.2f},\"moves\":{},\"games_finished\":{},\"moves_per_s\":{:.1f},"
            "\"games_per_s\":{:.2f},\"errors\":{},\"move_ms\":{{\"p50\":{:.3f},\"p90\":{:.3f},\"p99\":{:.3f},\"max\":{:.3f}}},"
            "\"push_ms\":{{\"p50\":{:.3f},\"p90\":{:.3f},\"p99\":{:.3f},\"max\":{:.3f}}}}}\n",
            o.games, elapsed, totals.moves, totals.games_finished, moves_per_s, games_per_s, totals.errors, mv.p50, mv.p90, mv.p99,
            mv.max, push.p50, push.p90, push.p99, push.max);
    } else {
        std::cout << std::format("concurrent games {}  elapsed {:.1f} s\n", o.games, elapsed)
                  << std::format("moves {}  ({:.1f} moves/s)   games finished {}  ({:.2f} games/s)   errors {}\n", totals.moves,
                                 moves_per_s, totals.games_finished, games_per_s, totals.errors)
                  << std::format("move latency ms   p50 {:.3f}  p90 {:.3f}  p99 {:.3f}  p99.9 {:.3f}  max {:.3f}\n", mv.p50, mv.p90,
                                 mv.p99, mv.p999, mv.max)
                  << std::format("push latency ms   p50 {:.3f}  p90 {:.3f}  p99 {:.3f}  p99.9 {:.3f}  max {:.3f}\n", push.p50,
                                 push.p90, push.p99, push.p999, push.max);
    }
    for (const auto& e : totals.first_errors) std::cerr << "error: " << e << "\n";
    return totals.errors == 0 ? 0 : 1;
}

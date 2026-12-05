// chess_client: play and spectate on a chess_server from a terminal.
//
//   chess_client [--host H] [--port P] [--tls-ca FILE [--tls-name NAME]] <command>
//
//   register USER PASSWORD
//   play USER PASSWORD [OPPONENT]   challenge OPPONENT (or join matchmaking), then play:
//                                   type moves in UCI or SAN ("e2e4", "Nf3"), or "resign"
//   spectate GAME_ID                watch a game live (WebSocket)
//   history [LIMIT]                 finished games (REST: GET /api/games)
//   discover [SECONDS]              servers announcing themselves on the LAN (UDP)
//   resolve HOST [PORT]             what DNS says about a host name
//   ready                           GET /api/ready: exit 0 if the server is ready (health checks, deploy scripts)
//   metrics                         GET /metrics (Prometheus text)
//
// Defaults: --host 127.0.0.1 --port 7878 (7879 if --tls-ca is given).

#include <chrono>
#include <format>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "core/game.hpp"
#include "core/notation.hpp"
#include "net/client.hpp"
#include "net/discovery.hpp"

namespace {

using namespace chess;
using namespace std::chrono_literals;

int usage() {
    std::cerr << "usage: chess_client [--host H] [--port P] [--tls-ca FILE [--tls-name NAME]] <command>\n"
                 "commands: register USER PASS | play USER PASS [OPPONENT] | spectate GAME_ID |\n"
                 "          history [LIMIT] | discover [SECONDS] | resolve HOST [PORT] | ready | metrics\n";
    return 2;
}

int fail(const net::ClientError& e) {
    std::cerr << "error (" << net::to_string(e.kind) << "): " << e.message << '\n';
    return 1;
}

std::string describe(const net::Message& m) {
    if (const auto* s = std::get_if<net::GameState>(&m)) {
        std::string moves;
        for (const auto& mv : s->moves) moves += mv + ' ';
        return std::format("game {}: {} (White) vs {} (Black) [{}] moves: {}", s->game_id, s->white, s->black, s->result, moves);
    }
    if (const auto* p = std::get_if<net::MovePlayed>(&m)) return std::format("ply {}: {}  {}", p->ply, p->uci, p->fen);
    if (const auto* o = std::get_if<net::GameOver>(&m)) {
        return std::format("game over: {} ({}), stored as #{}", o->result, o->reason, o->archive_id);
    }
    if (const auto* c = std::get_if<net::Challenge>(&m)) {
        return std::format("{} challenges you: run 'play ... {}' to accept", c->opponent, c->opponent);
    }
    if (const auto* e = std::get_if<net::Error>(&m)) return std::format("error: {}", e->message);
    return std::string(net::type_name(m));
}

int play(net::ChessClient& client, const std::string& user, const std::string& password, const std::string& opponent) {
    if (auto r = client.login(user, password); !r) return fail(r.error());
    // A resumed or already-running game may come first; otherwise challenge.
    auto state = client.wait_for<net::GameState>(200ms);
    if (!state) {
        if (auto r = client.challenge(opponent); !r) return fail(r.error());
        std::cout << (opponent.empty() ? "waiting for an opponent...\n" : "challenge sent, waiting for " + opponent + "...\n");
        while (!state) state = client.wait_for<net::GameState>(1s);
    }
    const Color me = state->white == user ? Color::White : Color::Black;
    std::cout << describe(*state) << "\nyou play " << (me == Color::White ? "White" : "Black") << '\n';

    auto start = Position::from_fen(StartFen);
    Game game(*start);
    for (const auto& m : state->moves) game.play_uci(m);

    for (;;) {
        // Drain pushes first: the opponent's move, or the end of the game.
        while (auto event = client.next_event(game.position().side_to_move() == me ? 0ms : 500ms)) {
            if (const auto* p = std::get_if<net::MovePlayed>(&*event); p && p->game_id == state->game_id) {
                if (p->ply > game.moves().size()) game.play_uci(p->uci);
                std::cout << "  " << p->uci << '\n';
            } else if (const auto* o = std::get_if<net::GameOver>(&*event); o && o->game_id == state->game_id) {
                std::cout << ascii_board(game.position()) << describe(*event) << '\n';
                return 0;
            } else {
                std::cout << describe(*event) << '\n';
            }
            if (game.position().side_to_move() == me) break;
        }
        if (game.position().side_to_move() != me) continue;

        std::cout << ascii_board(game.position()) << "your move> " << std::flush;
        std::string input;
        if (!std::getline(std::cin, input)) return 0;
        if (input == "resign") {
            if (auto r = client.resign(state->game_id); !r) return fail(r.error());
            continue;
        }
        std::string uci = input;
        if (auto san = parse_san(game.position(), input)) uci = to_uci(*san);
        auto r = client.move(state->game_id, uci);
        if (!r) {
            std::cout << "  " << r.error().message << '\n';
            continue;
        }
        game.play_uci(uci);
    }
}

}  // namespace

int main(int argc, char** argv) {
    net::ClientOptions options;
    std::string ca_file;
    std::string tls_name;
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if ((arg == "--host" || arg == "--port" || arg == "--tls-ca" || arg == "--tls-name") && i + 1 < argc) {
            const std::string v = argv[++i];
            if (arg == "--host") options.host = v;
            else if (arg == "--port") options.port = v;
            else if (arg == "--tls-ca") ca_file = v;
            else tls_name = v;
        } else {
            args.push_back(arg);
        }
    }
    if (args.empty()) return usage();
    if (!ca_file.empty()) {
        std::ifstream in(ca_file, std::ios::binary);
        std::ostringstream pem;
        pem << in.rdbuf();
        options.tls = net::TlsClientConfig{pem.str(), tls_name, true};
    }
    if (options.port.empty()) options.port = options.tls ? "7879" : "7878";
    const std::string& command = args[0];

    if (command == "resolve" && args.size() >= 2) {
        auto r = net::resolve(args[1], args.size() >= 3 ? args[2] : "80");
        if (!r) {
            std::cerr << "resolve failed: " << net::to_string(r.error().kind) << ": " << r.error().message << '\n';
            return 1;
        }
        for (const auto& a : *r) std::cout << a << '\n';
        return 0;
    }
    if (command == "discover") {
        net::ListenerOptions l;
        auto listener = net::DiscoveryListener::start(l);
        if (!listener) {
            std::cerr << "can't listen for announcements\n";
            return 1;
        }
        const int seconds = args.size() >= 2 ? std::stoi(args[1]) : 3;
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        for (const auto& s : listener->servers()) {
            std::cout << std::format("{} at {}:{}{}\n", s.announcement.name, s.address, s.announcement.port,
                                     s.announcement.tls ? " (TLS)" : "");
        }
        return 0;
    }
    if ((command == "history" || command == "spectate" || command == "ready" || command == "metrics") && options.tls) {
        // The CLI's HTTP and WebSocket helpers speak plain TCP only (a browser
        // or curl can use the TLS port).
        std::cerr << command << " uses the plain port: drop --tls-ca\n";
        return 2;
    }
    if (command == "ready" || command == "metrics") {
        // Track 12: for container health checks and deploy scripts (no curl needed).
        auto r = net::http_get(options.host, options.port, command == "ready" ? "/api/ready" : "/metrics", 3s);
        if (!r) return fail(r.error());
        std::cout << r->body << (r->body.ends_with('\n') ? "" : "\n");
        return r->status == 200 ? 0 : 1;
    }
    if (command == "history") {
        auto r = net::http_get(options.host, options.port, "/api/games?limit=" + (args.size() >= 2 ? args[1] : std::string("20")));
        if (!r) return fail(r.error());
        std::cout << "HTTP " << r->status << '\n' << r->body << '\n';
        return r->status == 200 ? 0 : 1;
    }
    if (command == "spectate" && args.size() >= 2) {
        auto s = net::Spectator::connect(options.host, options.port, std::stoull(args[1]));
        if (!s) return fail(s.error());
        for (;;) {
            if (auto event = (*s)->next_event(60s)) {
                std::cout << describe(*event) << '\n';
                if (std::holds_alternative<net::GameOver>(*event)) return 0;
            }
        }
    }

    auto client = net::ChessClient::connect(options);
    if (!client) return fail(client.error());
    if (command == "register" && args.size() >= 3) {
        if (auto r = (*client)->register_user(args[1], args[2]); !r) return fail(r.error());
        std::cout << "registered " << args[1] << '\n';
        return 0;
    }
    if (command == "play" && args.size() >= 3) return play(**client, args[1], args[2], args.size() >= 4 ? args[3] : "");
    return usage();
}

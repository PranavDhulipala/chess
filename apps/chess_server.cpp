// chess_server: online play, REST game history and WebSocket spectating.
//
//   chess_server [options]
//     --bind ADDR          listen address (default 127.0.0.1; 0.0.0.0 for other machines)
//     --port N             binary protocol + HTTP + WebSocket (default 7878; 0 = any)
//     --db FILE            SQLite game database (default chess_server.db; ":memory:" for none on disk)
//     --tls-cert FILE      PEM certificate chain  } both: also listen with TLS
//     --tls-key FILE       PEM private key        }  (or $CHESS_SERVER_TLS_KEY / $CHESS_SERVER_TLS_KEY_FILE;
//                                                    the file must be private: mode 0600 on Linux)
//     --tls-port N         TLS port (default 7879)
//     --announce           announce on the LAN (UDP multicast 239.255.43.21:47321)
//     --threads N          I/O threads (default 1)
//     --idle-timeout S     close silent connections after S seconds (default 60)
//     --quiet              no log lines
//
// Stop it with Ctrl-C. Then try:
//   chess_client register alice secret && chess_client play alice secret
//   curl http://127.0.0.1:7878/api/games
//   a browser on http://127.0.0.1:7878/

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

#include "chesscpp/version.hpp"
#include "net/auth.hpp"
#include "net/discovery.hpp"
#include "net/server.hpp"
#include "security/bounded.hpp"
#include "security/crash_handler.hpp"
#include "security/secrets.hpp"
#include "storage/sqlite_repository.hpp"

namespace {

std::atomic<bool> stop_requested{false};
extern "C" void on_signal(int) { stop_requested = true; }

std::optional<std::string> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

int usage() {
    std::cerr << "usage: chess_server [--bind ADDR] [--port N] [--db FILE] [--tls-cert F --tls-key F [--tls-port N]]\n"
                 "                    [--announce] [--threads N] [--idle-timeout S] [--quiet]\n";
    return 2;
}

}  // namespace

// Numbers from the command line: the whole argument, in range (std::stoi
// would accept "80x", throw on "x", and 70000 would wrap in a uint16_t).
template <typename T>
T number_arg(const std::string& arg, const std::string& text, T max) {
    if (auto v = chess::security::parse_uint<T>(text, max)) return *v;
    std::cerr << arg << ": expected a number from 0 to " << max << ", got \"" << text << "\"\n";
    std::exit(usage());
}

int main(int argc, char** argv) {
    using namespace chess;
    security::install_crash_handler_from_env(version::full);  // opt-in: CHESSCPP_CRASH_DIR
    net::ServerOptions options;
    options.port = 7878;
    options.tls_port = 7879;
    std::string db_path = "chess_server.db";
    std::string cert_file, key_file;
    bool announce = false;
    bool quiet = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::cerr << arg << " needs a value\n";
                std::exit(usage());
            }
            return argv[++i];
        };
        if (arg == "--bind") options.bind_address = value();
        else if (arg == "--port") options.port = number_arg<std::uint16_t>(arg, value(), 65535);
        else if (arg == "--tls-port") options.tls_port = number_arg<std::uint16_t>(arg, value(), 65535);
        else if (arg == "--db") db_path = value();
        else if (arg == "--tls-cert") cert_file = value();
        else if (arg == "--tls-key") key_file = value();
        else if (arg == "--threads") options.threads = static_cast<int>(number_arg<unsigned>(arg, value(), 256));
        else if (arg == "--idle-timeout") options.idle_timeout = std::chrono::seconds(number_arg<unsigned>(arg, value(), 86400));
        else if (arg == "--announce") announce = true;
        else if (arg == "--quiet") quiet = true;
        else return usage();
    }

    if (!cert_file.empty() || !key_file.empty()) {
        // Track 11: the private key is a secret. It never comes from the
        // repository: from a private file (--tls-key, checked like any secret
        // file), or from $CHESS_SERVER_TLS_KEY(_FILE) as containers pass it.
        auto cert = read_file(cert_file);
        auto key = key_file.empty() ? security::load_secret("CHESS_SERVER_TLS_KEY")
                                    : security::read_secret_file(key_file);
        if (!cert) {
            std::cerr << "can't read --tls-cert " << cert_file << '\n';
            return 1;
        }
        if (!key) {
            std::cerr << "TLS private key: " << key.error() << '\n';
            return 1;
        }
        options.tls = net::TlsServerConfig{*cert, std::string(key->reveal())};
    }
    if (!quiet) {
        options.log = [](std::string_view line) {
            const auto now = std::chrono::system_clock::now();
            std::cerr << std::format("{:%H:%M:%S} {}\n", std::chrono::floor<std::chrono::seconds>(now), line);
        };
    }

    auto repo = storage::SqliteRepository::open(db_path);
    if (!repo) {
        std::cerr << "can't open " << db_path << ": " << repo.error().what() << '\n';
        return 1;
    }
    net::GameService service({}, repo->get());
    net::ChessServer server(options, service);
    if (auto started = server.start(); !started) {
        std::cerr << started.error() << '\n';
        return 1;
    }

    std::unique_ptr<net::DiscoveryAnnouncer> announcer;
    if (announce) {
        net::AnnouncerOptions a;
        a.announcement = {net::random_hex(8), 0, server.port(), false, options.name};
        announcer = net::DiscoveryAnnouncer::start(a);
        if (!announcer) std::cerr << "can't start the LAN announcer\n";
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    while (!stop_requested) std::this_thread::sleep_for(std::chrono::milliseconds(100));

    announcer.reset();
    server.stop();
    const auto s = server.stats();
    std::cerr << std::format("bye: {} connections, {} frames, {} bad, {} rate-limited, {} idle timeouts, {} slow consumers\n",
                             s.accepted, s.frames, s.bad_frames, s.rate_limited, s.idle_timeouts, s.slow_consumers);
    return 0;
}

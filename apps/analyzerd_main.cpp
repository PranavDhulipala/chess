// chess_analyzerd: the ChessCpp analysis daemon (Linux).
//
//   chess_analyzerd [--socket PATH] [--engine EXE] [--book FILE] [--plugin-dir DIR]
//                   [--no-plugins] [--level-triggered] [--movetime MS] [--idle-timeout MS]
//                   [--drain-timeout MS] [--max-clients N] [--core-dumps] [--debug] [--supervise]
//
// Runs in the foreground and logs to stderr: under systemd that is the
// journal; there is no double-fork "daemonize" (a 1990s technique that hides
// the process from its supervisor). See packaging/systemd/ for the units.

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <csignal>

#include "daemon/event_loop.hpp"
#include "daemon/log.hpp"
#include "daemon/plugin_engine.hpp"
#include "daemon/plugin_host.hpp"
#include "daemon/proc.hpp"
#include "daemon/protocol.hpp"
#include "daemon/server.hpp"
#include "daemon/supervisor.hpp"
#include "daemon/systemd.hpp"
#include "engine/uci_engine.hpp"
#include "security/crash_handler.hpp"

#include "chesscpp/version.hpp"

#ifndef CHESSCPP_PLUGIN_SUBDIR
#define CHESSCPP_PLUGIN_SUBDIR "lib/chesscpp/plugins"
#endif
#ifndef CHESSCPP_DATA_SUBDIR
#define CHESSCPP_DATA_SUBDIR "share/chesscpp"
#endif

using namespace chess;
using namespace chess::daemon;
namespace fs = std::filesystem;

namespace {

const char* const Usage = R"(usage: chess_analyzerd [options]
  --socket PATH        listen here (default: socket activation, else $CHESS_ANALYZERD_SOCKET or a per-user path)
  --engine EXE         analyse with this UCI engine (e.g. /usr/games/stockfish); default: plugins, one ply
  --book FILE          opening book (default: <prefix>/share/chesscpp/book.bin if present)
  --plugin-dir DIR     load *.so plugins from DIR (default: <prefix>/lib/chesscpp/plugins)
  --no-plugins         load no plugins
  --level-triggered    use level-triggered epoll for clients (default: edge-triggered)
  --movetime MS        default analysis time (300)
  --idle-timeout MS    close idle clients after MS (60000)
  --drain-timeout MS   on SIGTERM, wait at most MS for running analyses (5000)
  --max-clients N      (512, and at most the file-descriptor limit allows)
  --core-dumps         allow core dumps (RLIMIT_CORE)
  --debug              log debug messages
  --supervise          run the daemon as a child and restart it when it dies
  --sandbox-engine     run the engine with no capabilities, no_new_privs and a seccomp allowlist
                       (CHESSCPP_CRASH_DIR=DIR in the environment: write crash reports there)
)";

struct Options {
    std::string socket_path;
    std::string engine;
    std::optional<fs::path> book;
    std::optional<fs::path> plugin_dir;
    bool no_plugins = false;
    bool level_triggered = false;
    int movetime = 300;
    int idle_timeout = 60'000;
    int drain_timeout = 5'000;
    int max_clients = 512;
    bool core_dumps = false;
    bool debug = false;
    bool supervise = false;
    bool sandbox_engine = false;
    std::vector<std::string> args_without_supervise;
};

[[noreturn]] void usage_error(const std::string& message) {
    std::fprintf(stderr, "chess_analyzerd: %s\n%s", message.c_str(), Usage);
    std::exit(2);
}

int to_int(std::string_view s, std::string_view option) {
    int v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size() || v <= 0) usage_error(std::string(option) + ": expected a positive number");
    return v;
}

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) usage_error(std::string(a) + " needs a value");
            o.args_without_supervise.emplace_back(argv[i + 1]);
            return argv[++i];
        };
        if (a != "--supervise") o.args_without_supervise.emplace_back(a);
        if (a == "--help" || a == "-h") {
            std::fputs(Usage, stdout);
            std::exit(0);
        } else if (a == "--socket") o.socket_path = value();
        else if (a == "--engine") o.engine = value();
        else if (a == "--book") o.book = value();
        else if (a == "--plugin-dir") o.plugin_dir = value();
        else if (a == "--no-plugins") o.no_plugins = true;
        else if (a == "--level-triggered") o.level_triggered = true;
        else if (a == "--movetime") o.movetime = to_int(value(), a);
        else if (a == "--idle-timeout") o.idle_timeout = to_int(value(), a);
        else if (a == "--drain-timeout") o.drain_timeout = to_int(value(), a);
        else if (a == "--max-clients") o.max_clients = to_int(value(), a);
        else if (a == "--core-dumps") o.core_dumps = true;
        else if (a == "--debug") o.debug = true;
        else if (a == "--supervise") o.supervise = true;
        else if (a == "--sandbox-engine") o.sandbox_engine = true;
        else usage_error("unknown option " + std::string(a));
    }
    return o;
}

// The install prefix, found from our own location: <prefix>/sbin/chess_analyzerd
// (installed) or <build>/bin/chess_analyzerd (build tree, same layout). No
// absolute paths compiled in, so the package is relocatable.
fs::path prefix_dir() {
    std::error_code ec;
    const auto self = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path("/usr") : self.parent_path().parent_path();
}

int run_daemon(const Options& o) {
    const FileLimit nofile = raise_file_limit();
    allow_core_dumps(o.core_dumps);

    // Block the signals *before* any thread exists (the engine starts
    // threads): every thread inherits the mask, so SIGTERM can only be
    // picked up through the signalfd, by the loop.
    UniqueFd signals = make_signalfd({SIGTERM, SIGINT, SIGHUP});

    auto listen = take_listen_fds();
    if (!listen) {
        log_error("socket activation: {}", listen.error());
        return 1;
    }
    if (listen->size() > 1) log_warning("{} sockets passed; using the first", listen->size());

    PluginHost plugins;
    if (!o.no_plugins) {
        const fs::path dir = o.plugin_dir.value_or(prefix_dir() / CHESSCPP_PLUGIN_SUBDIR);
        for (const auto& err : plugins.load_directory(dir)) log_warning("plugin: {}", err);
        for (const auto& p : plugins.plugins()) log_info("plugin {}: {}", p.name(), p.description());
    }

    std::unique_ptr<IEngine> engine;
    if (!o.engine.empty()) {
        UciEngine::Options engine_options{.exe = o.engine};
        if (o.sandbox_engine) engine_options.sandbox = security::SandboxPolicy{};
        auto uci = UciEngine::start(engine_options);
        if (uci) {
            log_info("engine: {}", (*uci)->name());
            engine = std::move(*uci);
        } else {
            log_warning("engine {}: {}; falling back to the plugins", o.engine, uci.error());
        }
    }
    if (!engine) engine = std::make_unique<PluginEngine>(plugins);

    ServerConfig config;
    config.socket_path = o.socket_path.empty() ? default_socket_path() : o.socket_path;
    config.listen_fd = listen->empty() ? -1 : listen->front().release();
    config.signal_fd = signals.get();
    if (o.book) config.book_path = *o.book;
    else if (const auto def = prefix_dir() / CHESSCPP_DATA_SUBDIR / "book.bin"; fs::exists(def)) config.book_path = def;
    config.edge_triggered = !o.level_triggered;
    // Leave headroom for the engine's pipes, plugins, the book, epoll, ...
    config.max_clients = std::min<std::size_t>(static_cast<std::size_t>(o.max_clients), nofile.soft > 64 ? nofile.soft - 64 : 1);
    config.idle_timeout = std::chrono::milliseconds(o.idle_timeout);
    config.drain_timeout = std::chrono::milliseconds(o.drain_timeout);
    config.default_movetime = std::chrono::milliseconds(o.movetime);

    // Destroyed in reverse order: server, then engine, then plugins.
    Server server(std::move(config), *engine, plugins);
    notify("READY=1\nSTATUS=serving");
    server.run();
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const Options o = parse(argc, argv);
    log_init(detect_log_style(), o.debug ? LogLevel::Debug : LogLevel::Info);
    security::install_crash_handler_from_env(version::full);  // opt-in (track 11)
    try {
        if (o.supervise) {
            UniqueFd signals = make_signalfd({SIGTERM, SIGINT, SIGHUP});
            auto listen = take_listen_fds();
            if (!listen) {
                log_error("socket activation: {}", listen.error());
                return 1;
            }
            SupervisorOptions s;
            std::error_code ec;
            s.child_argv.push_back(fs::read_symlink("/proc/self/exe", ec).string());
            s.child_argv.insert(s.child_argv.end(), o.args_without_supervise.begin(), o.args_without_supervise.end());
            for (const auto& fd : *listen) s.listen_fds.push_back(fd.get());
            s.signal_fd = signals.get();
            return run_supervisor(s);
        }
        return run_daemon(o);
    } catch (const std::exception& e) {
        log_error("{}", e.what());
        return 1;
    }
}

#include "engine/uci_engine.hpp"

#include <algorithm>
#include <format>

#include "core/position.hpp"

namespace chess {

namespace {
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
}  // namespace

UciEngine::Session::~Session() {
    process.kill();  // makes a blocked read_line() in the reader return std::nullopt
    lines.close();   // and wakes the reader if it is blocked pushing into a full queue
    // Members are destroyed in reverse order: `reader` (joins) first, then `lines`, then `process`.
}

UciEngine::UciEngine(Options options) : options_(std::move(options)) {}

std::expected<std::unique_ptr<UciEngine>, std::string> UciEngine::start(Options options) {
    std::unique_ptr<UciEngine> engine(new UciEngine(std::move(options)));
    if (auto ok = engine->launch(); !ok) return std::unexpected(ok.error());
    engine->worker_ = std::jthread([e = engine.get()](std::stop_token stop) { e->worker_loop(stop); });
    return engine;
}

UciEngine::~UciEngine() {
    // BEGIN SOLUTION(track4): Shut down in order: no new requests, cancel queued ones, stop the search, join the worker, quit the engine.
    requests_.close();
    for (auto& p : requests_.drain()) p.done(std::unexpected("cancelled"));
    worker_.request_stop();
    stop();
    if (worker_.joinable()) worker_.join();
    shutdown_session();
    // END SOLUTION
}

std::expected<void, std::string> UciEngine::launch() {
    // BEGIN SOLUTION(track4): Spawn the engine, start a reader thread that pushes every line into the session's queue, then do the "uci"/"uciok" handshake.
    std::optional<security::Sandbox> sandbox;  // track 11; must outlive spawn() (the child copies it)
    SpawnOptions spawn_options;
    if (options_.sandbox) {
        auto prepared = security::Sandbox::prepare(*options_.sandbox);
        if (!prepared) return std::unexpected("sandbox: " + prepared.error());
        sandbox.emplace(std::move(*prepared));
        spawn_options = {&security::Sandbox::apply_in_child, &*sandbox};
    }
    auto process = ChildProcess::spawn(options_.exe, {}, spawn_options);
    if (!process) return std::unexpected(process.error());

    auto session = std::make_unique<Session>(std::move(*process));
    session->reader = std::jthread([s = session.get()] {
        while (auto line = s->process.read_line()) {
            if (!s->lines.push(std::move(*line))) break;
        }
        s->lines.close();  // end of file: tell the worker the engine is gone
    });
    {
        std::lock_guard lock(session_mutex_);
        session_ = std::move(session);
    }
    option_cache_.clear();

    if (!send("uci")) return std::unexpected("cannot talk to the engine");
    std::string name;
    const auto deadline = Clock::now() + options_.startup_timeout;
    for (;;) {
        const auto left = std::chrono::duration_cast<milliseconds>(deadline - Clock::now());
        auto line = left.count() > 0 ? session_->lines.pop_for(left) : std::nullopt;
        if (!line) return std::unexpected("the engine did not answer \"uci\" (is it a UCI engine?)");
        if (line->starts_with("id name ")) name = line->substr(8);
        if (*line == "uciok") break;
    }
    {
        std::lock_guard lock(session_mutex_);
        name_ = name;
    }
    set_option("Threads", std::to_string(options_.threads));
    set_option("Hash", std::to_string(options_.hash_mb));
    send("isready");
    if (!wait_for_line("readyok", options_.startup_timeout)) return std::unexpected("the engine did not answer \"isready\"");
    return {};
    // STUB return std::unexpected("UciEngine::launch is not implemented yet");
    // END SOLUTION
}

void UciEngine::shutdown_session() {
    std::unique_ptr<Session> session;
    {
        std::lock_guard lock(session_mutex_);
        session = std::move(session_);
    }
    if (!session) return;
    // Polite first: ask it to quit and give it a moment. Then force it.
    session->process.write_line("quit");
    if (!session->process.wait_for(milliseconds(1000))) session->process.kill();
    // ~Session joins the reader.
}

void UciEngine::search_async(SearchRequest request, SearchCallback done) {
    Pending p{std::move(request), std::move(done)};
    if (!requests_.try_push(std::move(p))) {
        // try_push only moves from `p` on success, so the callback is still ours.
        p.done(std::unexpected(requests_.closed() ? "the engine is shut down" : "too many searches queued"));
    }
}

void UciEngine::stop() { send("stop"); }

void UciEngine::cancel_pending() {
    for (auto& p : requests_.drain()) p.done(std::unexpected("cancelled"));
    stop();
}

std::string UciEngine::name() const {
    std::lock_guard lock(session_mutex_);
    return name_;
}

int UciEngine::restarts() const {
    std::lock_guard lock(session_mutex_);
    return restarts_;
}

bool UciEngine::send(std::string_view command) {
    std::lock_guard lock(session_mutex_);
    return session_ && session_->process.write_line(command);
}

std::optional<std::string> UciEngine::wait_for_line(std::string_view prefix, milliseconds timeout) {
    const auto deadline = Clock::now() + timeout;
    for (;;) {
        const auto left = std::chrono::duration_cast<milliseconds>(deadline - Clock::now());
        if (left.count() <= 0 || !session_) return std::nullopt;
        auto line = session_->lines.pop_for(left);
        if (!line) {
            if (session_->lines.closed()) return std::nullopt;
            continue;
        }
        if (line->starts_with(prefix)) return line;
    }
}

void UciEngine::set_option(const std::string& name, const std::string& value) {
    auto it = option_cache_.find(name);
    if (it != option_cache_.end() && it->second == value) return;  // already set: don't resend
    send(std::format("setoption name {} value {}", name, value));
    option_cache_[name] = value;
}

void UciEngine::apply_strength(const Strength& s) {
    if (s.elo) {
        set_option("Skill Level", "20");
        set_option("UCI_LimitStrength", "true");
        set_option("UCI_Elo", std::to_string(*s.elo));
    } else {
        set_option("UCI_LimitStrength", "false");
        set_option("Skill Level", std::to_string(s.skill_level));
    }
}

void UciEngine::worker_loop(std::stop_token stop) {
    // BEGIN SOLUTION(track4): Pop requests until the queue closes; run each search; if it failed, restart the engine; always call the callback.
    while (auto pending = requests_.pop()) {
        if (stop.stop_requested()) {
            pending->done(std::unexpected("cancelled"));
            continue;
        }
        if (!session_) {  // the last restart failed: try again now
            if (auto ok = launch(); !ok) {
                pending->done(std::unexpected("the engine is not running: " + ok.error()));
                continue;
            }
        }
        SearchOutcome outcome = run_search(pending->request);
        if (!outcome && outcome.error().starts_with("engine:")) {
            // Crashed or hung: replace the process so the next search works.
            shutdown_session();
            if (launch()) {
                std::lock_guard lock(session_mutex_);
                ++restarts_;
            }
        }
        try {
            pending->done(std::move(outcome));
        } catch (...) {
            // A throwing callback must not kill the worker thread (that would
            // call std::terminate). The caller's bug, the caller's problem.
        }
    }
    // END SOLUTION
}

SearchOutcome UciEngine::run_search(const SearchRequest& request) {
    // Stockfish crashes on impossible positions (e.g. the side not to move in
    // check), so check the position with our own rules first.
    if (!supports(request.variant))
        return std::unexpected(std::format("this engine does not play {}", variant_name(request.variant)));
    if (auto pos = Position::from_fen(request.fen, request.variant); !pos)
        return std::unexpected("invalid position: " + pos.error());

    // BEGIN SOLUTION(track4): Set options, sync with isready, send position + go, then collect info lines until bestmove, with a deadline.
    apply_strength(request.strength);
    set_option("MultiPV", std::to_string(std::max(1, request.multipv)));
    // Track 13: Chess960 castles king-takes-rook ("e1h1"), as our own notation does.
    // Sent only once a 960 game has been asked for, so standard sessions see nothing new.
    if (request.variant == Variant::Chess960 || option_cache_.contains("UCI_Chess960"))
        set_option("UCI_Chess960", request.variant == Variant::Chess960 ? "true" : "false");
    send("isready");
    if (!wait_for_line("readyok", options_.startup_timeout)) return std::unexpected("engine: no answer to isready");

    send("position fen " + request.fen);
    send(std::format("go movetime {}", request.movetime.count()));

    std::map<int, InfoLine> lines;  // latest line for each multipv index
    auto deadline = Clock::now() + request.movetime + options_.search_margin;
    bool stop_sent = false;
    for (;;) {
        const auto left = std::chrono::duration_cast<milliseconds>(deadline - Clock::now());
        if (left.count() <= 0) {
            if (stop_sent) return std::unexpected("engine: stopped responding");
            send("stop");  // give it one chance to finish
            stop_sent = true;
            deadline = Clock::now() + milliseconds(2000);
            continue;
        }
        auto line = session_->lines.pop_for(left);
        if (!line) {
            if (session_->lines.closed()) return std::unexpected("engine: exited unexpectedly");
            continue;
        }
        if (auto info = parse_info(*line)) {
            const int k = info->multipv;
            // Keep lines that have moves; a scoreless-pv line never replaces a full one.
            if (!info->pv.empty() || !lines.contains(k)) lines[k] = std::move(*info);
        } else if (auto best = parse_bestmove(*line)) {
            SearchResult result;
            result.bestmove = std::move(best->move);
            for (auto& [index, line_info] : lines) result.lines.push_back(std::move(line_info));
            return result;
        }
    }
    // STUB return std::unexpected("UciEngine::run_search is not implemented yet");
    // END SOLUTION
}

}  // namespace chess

#include "app/online_game_controller.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <utility>
#include <variant>

#include "core/notation.hpp"
#include "net/client.hpp"

namespace chess {

namespace {

using namespace std::chrono_literals;

std::string describe(const net::ClientError& e) {
    std::string out(net::to_string(e.kind));
    if (e.kind == net::ClientErrorKind::Server) out = std::string(net::to_string(e.code));
    if (!e.message.empty()) out += ": " + e.message;
    return out;
}

Outcome outcome_of(std::string_view result) {
    if (result == "1-0") return Outcome::WhiteWins;
    if (result == "0-1") return Outcome::BlackWins;
    if (result == "1/2-1/2") return Outcome::Draw;
    return Outcome::Ongoing;
}

Ending ending_of(std::string_view reason) {
    const auto has = [&](std::string_view s) { return reason.find(s) != std::string_view::npos; };
    if (has("checkmate")) return Ending::Checkmate;
    if (has("stalemate")) return Ending::Stalemate;
    if (has("50-move") || has("fifty")) return Ending::FiftyMoveRule;
    if (has("repetition")) return Ending::ThreefoldRepetition;
    if (has("insufficient")) return Ending::InsufficientMaterial;
    if (has("resign")) return Ending::Resignation;
    if (has("time")) return Ending::Timeout;
    if (has("agree")) return Ending::DrawAgreed;
    return Ending::None;
}

}  // namespace

std::string_view to_string(OnlineState s) {
    switch (s) {
        case OnlineState::Offline: return "Offline";
        case OnlineState::Connecting: return "Connecting";
        case OnlineState::LoggedIn: return "LoggedIn";
        case OnlineState::Seeking: return "Seeking";
        case OnlineState::Playing: return "Playing";
    }
    return "?";
}

OnlineGameController::OnlineGameController(GameController& game, Executor& executor, Options options)
    : game_(game), executor_(executor), options_(options), net_([this](std::stop_token st) { run_net(st); }) {
    game_.add_listener(this);
}

OnlineGameController::~OnlineGameController() {
    *alive_ = false;  // results still queued for the owner thread are dropped
    game_.remove_listener(this);
    fail_pending("disconnected");
    jobs_.close();
    net_.request_stop();
    if (net_.joinable()) net_.join();  // the ChessClient is destroyed on the net thread
}

// ---------------------------------------------------------------------------
// The net thread
// ---------------------------------------------------------------------------

void OnlineGameController::run_net(std::stop_token stop) {
    std::unique_ptr<net::ChessClient> client;
    while (!stop.stop_requested()) {
        auto job = jobs_.pop_for(client ? options_.poll : std::chrono::milliseconds(200));
        if (job) (*job)(client);
        else if (jobs_.closed()) break;
        if (!client) continue;
        // Server pushes, in order, each handed to the owner thread.
        while (auto event = client->next_event(0ms)) {
            std::visit(
                [&](auto& e) {
                    using T = std::decay_t<decltype(e)>;
                    if constexpr (std::is_same_v<T, net::GameState>) {
                        to_owner([this, e] { start_game(e.game_id, e.white, e.black, e.moves); });
                    } else if constexpr (std::is_same_v<T, net::MovePlayed>) {
                        to_owner([this, e] { moved(e.game_id, e.ply, e.uci); });
                    } else if constexpr (std::is_same_v<T, net::GameOver>) {
                        to_owner([this, e] { finished(e.game_id, e.result, e.reason); });
                    } else if constexpr (std::is_same_v<T, net::Challenge>) {
                        to_owner([this, e] { challenged(e.opponent); });
                    }
                },
                *event);
        }
    }
    client.reset();  // joins the client's I/O thread, here
}

void OnlineGameController::submit(Job job) {
    if (!jobs_.try_push(std::move(job))) message("too many requests queued; try again");
}

void OnlineGameController::to_owner(std::function<void()> task) {
    executor_.post([alive = alive_, task = std::move(task)] {
        if (*alive) task();
    });
}

// ---------------------------------------------------------------------------
// Commands (owner thread)
// ---------------------------------------------------------------------------

void OnlineGameController::connect(OnlineSettings settings) {
    if (state_ != OnlineState::Offline) disconnect();
    user_ = settings.user;
    set_state(OnlineState::Connecting);
    message("Connecting to " + settings.host + ":" + settings.port + (settings.tls ? " (TLS)" : "") + "…");
    net::ClientOptions o;
    o.host = settings.host;
    o.port = settings.port;
    o.client_name = "ChessCpp";
    o.connect_timeout = options_.connect_timeout;
    o.request_timeout = options_.request_timeout;
    o.max_connect_attempts = options_.max_connect_attempts;
    submit([this, settings = std::move(settings), o = std::move(o)](std::unique_ptr<net::ChessClient>& client) mutable {
        client.reset();
        const auto fail = [this](std::string why) {
            to_owner([this, why = std::move(why)] {
                set_state(OnlineState::Offline);
                message(why);
            });
        };
        if (settings.tls) {
            net::TlsClientConfig tls;
            if (!settings.ca_file.empty()) {
                std::ifstream in(settings.ca_file, std::ios::binary);
                std::ostringstream pem;
                pem << in.rdbuf();
                if (!in || pem.str().empty()) return fail("Cannot read the CA file " + settings.ca_file);
                tls.ca_pem = pem.str();
            }
            o.tls = std::move(tls);
        }
        auto connected = net::ChessClient::connect(std::move(o));
        if (!connected) return fail("Cannot connect: " + describe(connected.error()));
        if (settings.create_account) {
            auto r = (*connected)->register_user(settings.user, settings.password);
            if (!r && !(r.error().kind == net::ClientErrorKind::Server && r.error().code == net::ErrorCode::UserExists))
                return fail("Cannot register: " + describe(r.error()));
        }
        auto ok = (*connected)->login(settings.user, settings.password);
        if (!ok) return fail("Cannot log in: " + describe(ok.error()));
        const std::string server = (*connected)->server_name();
        client = std::move(*connected);
        to_owner([this, user = ok->user, server] {
            if (state_ != OnlineState::Connecting) return;  // disconnected meanwhile
            user_ = user;
            set_state(OnlineState::LoggedIn);
            message("Logged in to " + server + " as " + user + ".");
        });
    });
}

void OnlineGameController::seek(const std::string& opponent) {
    if (state_ != OnlineState::LoggedIn && state_ != OnlineState::Seeking) {
        message(state_ == OnlineState::Playing ? "Finish this game first." : "Log in first.");
        return;
    }
    std::erase(challengers_, opponent);
    set_state(OnlineState::Seeking);
    message(opponent.empty() ? "Waiting for an opponent…" : "Challenging " + opponent + "…");
    submit([this, opponent](std::unique_ptr<net::ChessClient>& client) {
        if (!client) return;
        if (auto r = client->challenge(opponent); !r) {
            to_owner([this, why = describe(r.error())] {
                if (state_ == OnlineState::Seeking) set_state(OnlineState::LoggedIn);
                message("Challenge failed: " + why);
            });
        }
    });
}

void OnlineGameController::resign() {
    if (state_ != OnlineState::Playing) return;
    const auto id = game_id_;
    submit([this, id](std::unique_ptr<net::ChessClient>& client) {
        if (!client) return;
        if (auto r = client->resign(id); !r) to_owner([this, why = describe(r.error())] { message("Resign failed: " + why); });
    });
    game_.resign();  // at once here; the server's GameOver follows
}

void OnlineGameController::disconnect() {
    if (state_ == OnlineState::Offline) return;
    fail_pending("disconnected from the server");
    submit([](std::unique_ptr<net::ChessClient>& client) { client.reset(); });
    game_id_ = 0;
    server_moves_.clear();
    challengers_.clear();
    set_state(OnlineState::Offline);
    message("Disconnected.");
}

// ---------------------------------------------------------------------------
// Server events (owner thread)
// ---------------------------------------------------------------------------

void OnlineGameController::challenged(const std::string& by) {
    if (by.empty() || by == user_) return;
    if (std::ranges::find(challengers_, by) == challengers_.end()) challengers_.push_back(by);
    message(by + " challenges you.");
    notify([&](OnlineListener& l) { l.online_challenged(by); });
}

void OnlineGameController::start_game(std::uint64_t id, const std::string& white, const std::string& black,
                                      const std::vector<std::string>& moves) {
    if (state_ == OnlineState::Offline || state_ == OnlineState::Connecting) return;
    if (user_ != white && user_ != black) return;
    if (id == game_id_ && state_ == OnlineState::Playing) {
        // A resumed session (after a reconnect): catch up on moves we missed.
        for (std::size_t i = server_moves_.size(); i < moves.size(); ++i)
            moved(id, static_cast<std::uint32_t>(i + 1), moves[i]);
        return;
    }
    Game game;
    for (const std::string& uci : moves) {
        const auto m = parse_uci(game.position(), uci);
        if (!m || !game.play(*m)) {
            message("The server sent an illegal move: " + uci);
            return;
        }
    }
    game_id_ = id;
    color_ = user_ == white ? Color::White : Color::Black;
    opponent_name_ = color_ == Color::White ? black : white;
    std::erase(challengers_, opponent_name_);
    server_pos_ = game.position();
    server_moves_ = moves;
    fail_pending("a new game started");
    set_state(OnlineState::Playing);
    message("Game " + std::to_string(id) + ": " + white + " (White) vs " + black + " (Black).");
    notify([](OnlineListener& l) { l.online_game_starting(); });

    // No clocks online (the server has none), and the opponent's moves are
    // shown as soon as they arrive.
    GameSettings gs = game_.settings();
    gs.time_control = {};
    gs.min_engine_delay = Millis(0);
    game_.set_settings(gs);
    if (moves.empty()) game_.new_game(Position::start(), color_);
    else game_.resume_game(game, color_);
}

void OnlineGameController::moved(std::uint64_t id, std::uint32_t ply, const std::string& uci) {
    if (id != game_id_ || state_ != OnlineState::Playing) return;
    if (ply <= server_moves_.size()) return;  // the echo of our own move (or a repeat)
    if (ply != server_moves_.size() + 1) {
        message("Missed a move from the server (ply " + std::to_string(ply) + ").");
        return;
    }
    const auto m = parse_uci(server_pos_, uci);
    if (!m) {
        message("The server sent an illegal move: " + uci);
        return;
    }
    server_pos_.make_move(*m);
    server_moves_.push_back(uci);
    deliver_pending();
}

void OnlineGameController::finished(std::uint64_t id, const std::string& result, const std::string& reason,
                                    int retries) {
    if (id != game_id_) return;
    // The last move (a mate, say) may still be on its way into the
    // GameController: delivered, but its result is queued on the executor
    // behind us. Let it land first, so the board shows the final position.
    if (state_ == OnlineState::Playing && retries > 0 && controller_has_our_game() &&
        game_.game().moves().size() < server_moves_.size()) {
        to_owner([this, id, result, reason, retries] { finished(id, result, reason, retries - 1); });
        return;
    }
    if (state_ == OnlineState::Playing) set_state(OnlineState::LoggedIn);
    game_.end_game({outcome_of(result), ending_of(reason)});  // no-op if the board already ended it
    message("Game over: " + result + (reason.empty() ? "" : " (" + reason + ")") + ".");
    notify([&](OnlineListener& l) { l.online_game_over(result, reason); });
}

void OnlineGameController::connection_lost(const std::string& why) {
    fail_pending(why);
    message(why);
}

// ---------------------------------------------------------------------------
// The GameController side
// ---------------------------------------------------------------------------

bool OnlineGameController::controller_has_our_game() const {
    if (state_ != OnlineState::Playing || !game_.started() || game_.reviewing()) return false;
    const Game& g = game_.game();
    if (g.start_position().fen() != Position::start().fen()) return false;
    const auto moves = g.moves();
    const std::size_t common = std::min(moves.size(), server_moves_.size());
    for (std::size_t i = 0; i < common; ++i)
        if (to_uci(moves[i]) != server_moves_[i]) return false;
    return true;
}

void OnlineGameController::position_changed() {
    if (!controller_has_our_game()) return;
    const Game& g = game_.game();
    const auto moves = g.moves();
    const auto positions = g.positions();
    while (moves.size() > server_moves_.size()) {
        const std::size_t i = server_moves_.size();
        if (positions[i].side_to_move() != color_) break;  // not ours to send
        const std::string uci = to_uci(moves[i]);
        server_pos_.make_move(moves[i]);
        server_moves_.push_back(uci);
        send_move(uci);
    }
}

void OnlineGameController::send_move(const std::string& uci) {
    const auto id = game_id_;
    submit([this, id, uci](std::unique_ptr<net::ChessClient>& client) {
        if (!client) return;
        if (auto r = client->move(id, uci); !r) {
            to_owner([this, why = "The server refused " + uci + ": " + describe(r.error())] { connection_lost(why); });
        }
    });
}

void OnlineGameController::deliver_pending() {
    if (!pending_ || !controller_has_our_game()) return;
    const std::size_t k = game_.game().moves().size();
    if (k >= server_moves_.size()) return;  // the opponent hasn't moved yet
    SearchCallback done = std::move(*pending_);
    pending_.reset();
    SearchResult r;
    r.bestmove = server_moves_[k];
    done(std::move(r));
}

void OnlineGameController::fail_pending(const std::string& why) {
    if (!pending_) return;
    SearchCallback done = std::move(*pending_);
    pending_.reset();
    done(std::unexpected(why));
}

void OnlineGameController::RemoteOpponent::search_async(SearchRequest, SearchCallback done) {
    OnlineGameController& o = owner_;
    if (!o.controller_has_our_game()) {
        done(std::unexpected(std::string("no online game")));
        return;
    }
    o.fail_pending("cancelled");  // a newer request replaces an older one
    o.pending_ = std::move(done);
    o.deliver_pending();  // the move may be here already
}

void OnlineGameController::RemoteOpponent::cancel_pending() { owner_.fail_pending("cancelled"); }

void OnlineGameController::set_state(OnlineState s) {
    if (s == state_) return;
    state_ = s;
    notify([&](OnlineListener& l) { l.online_state_changed(s); });
}

void OnlineGameController::message(const std::string& text) {
    notify([&](OnlineListener& l) { l.online_message(text); });
}

}  // namespace chess

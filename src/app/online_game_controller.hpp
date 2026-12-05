#pragma once
// OnlineGameController: playing on a chess_server (track 8) from the app,
// without Qt.
//
//   owner (UI) thread                          net thread (std::jthread)
//   ─────────────────                          ─────────────────────────
//   connect()/seek()/resign() ──jobs queue──►  ChessClient (blocking calls,
//                                              its own Asio I/O thread inside)
//   GameController ◄── Executor::post ◄──────  results, and server events
//                                              (GameState, MovePlayed, GameOver,
//                                              Challenge) pumped by next_event()
//
// How the server drives the GameController: the opponent is an IEngine
// (opponent()) put behind the GameController's SwitchableEngine. When the
// GameController asks it for "the engine's move", it answers with the move
// the server reports for the other player. The player's own moves go the
// other way: this class is a GameListener, and every new move of the player
// in position_changed() is sent with ChessClient::move() (idempotent, retried
// across reconnects). A GameOver from the server (resignation, ...) ends the
// game with GameController::end_game().
//
// Threading: every public function is for the owner thread. ChessClient is
// touched only by the net thread. Results come back through the Executor, so
// listeners are called on the owner thread too.

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "app/executor.hpp"
#include "app/game_controller.hpp"
#include "engine/engine.hpp"
#include "util/blocking_queue.hpp"

namespace chess {

namespace net {
class ChessClient;
}

struct OnlineSettings {
    std::string host = "127.0.0.1";
    std::string port = "7878";
    bool tls = false;
    std::string ca_file;      // TLS: PEM file of the CA that signed the server; empty: the system's trust store
    std::string user;
    std::string password;     // never stored by the app
    bool create_account = false;  // register first (an existing account is fine)
};

enum class OnlineState { Offline, Connecting, LoggedIn, Seeking, Playing };
std::string_view to_string(OnlineState s);

class OnlineListener {
public:
    virtual ~OnlineListener() = default;
    virtual void online_state_changed(OnlineState /*state*/) {}
    virtual void online_message(const std::string& /*text*/) {}          // progress and errors, for a status line
    virtual void online_challenged(const std::string& /*by*/) {}         // accept with seek(by)
    // A game is about to start: point the GameController's player engine at
    // opponent() now. The GameController gets the game right after this.
    virtual void online_game_starting() {}
    virtual void online_game_over(const std::string& /*result*/, const std::string& /*reason*/) {}
};

class OnlineGameController final : private GameListener {
public:
    struct Options {
        std::chrono::milliseconds connect_timeout{4'000};
        std::chrono::milliseconds request_timeout{5'000};
        int max_connect_attempts = 2;
        std::chrono::milliseconds poll{20};  // how often the net thread looks for server events
    };

    OnlineGameController(GameController& game, Executor& executor, Options options);
    OnlineGameController(GameController& game, Executor& executor) : OnlineGameController(game, executor, Options{}) {}
    ~OnlineGameController() override;  // disconnects and joins the net thread
    OnlineGameController(const OnlineGameController&) = delete;
    OnlineGameController& operator=(const OnlineGameController&) = delete;

    void add_listener(OnlineListener* l) { listeners_.push_back(l); }
    void remove_listener(OnlineListener* l) { std::erase(listeners_, l); }

    // The online opponent, to put behind the GameController's player engine.
    IEngine& opponent() { return opponent_; }

    // --- commands (owner thread); results come through the listeners
    void connect(OnlineSettings settings);       // connect (TLS), register if asked, log in
    void seek(const std::string& opponent = {});  // challenge someone (or accept their challenge); empty: matchmaking
    void resign();                               // the current game
    void disconnect();

    // --- queries
    OnlineState state() const { return state_; }
    bool in_game() const { return state_ == OnlineState::Playing; }
    const std::string& user() const { return user_; }
    const std::string& opponent_name() const { return opponent_name_; }
    std::uint64_t game_id() const { return game_id_; }
    Color color() const { return color_; }
    const std::vector<std::string>& challenges() const { return challengers_; }

private:
    class RemoteOpponent final : public IEngine {
    public:
        explicit RemoteOpponent(OnlineGameController& owner) : owner_(owner) {}
        void search_async(SearchRequest request, SearchCallback done) override;
        void stop() override {}
        void cancel_pending() override;

    private:
        OnlineGameController& owner_;
    };

    using Job = std::function<void(std::unique_ptr<net::ChessClient>& client)>;

    void run_net(std::stop_token stop);
    void submit(Job job);
    // Runs `task` on the owner thread, unless this controller is gone by then.
    void to_owner(std::function<void()> task);

    void set_state(OnlineState s);
    void message(const std::string& text);
    // Server events, on the owner thread.
    void challenged(const std::string& by);
    void start_game(std::uint64_t id, const std::string& white, const std::string& black,
                    const std::vector<std::string>& moves);
    void moved(std::uint64_t id, std::uint32_t ply, const std::string& uci);
    void finished(std::uint64_t id, const std::string& result, const std::string& reason, int retries = 20);
    void connection_lost(const std::string& why);

    bool controller_has_our_game() const;  // is the GameController's game the server's game?
    void deliver_pending();
    void fail_pending(const std::string& why);
    void send_move(const std::string& uci);

    // GameListener: the player's new moves go to the server.
    void position_changed() override;

    template <typename F>
    void notify(F f) {
        const auto copy = listeners_;
        for (OnlineListener* l : copy) f(*l);
    }

    GameController& game_;
    Executor& executor_;
    Options options_;
    std::vector<OnlineListener*> listeners_;
    RemoteOpponent opponent_{*this};
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

    // Owner-thread state.
    OnlineState state_ = OnlineState::Offline;
    std::string user_;
    std::string opponent_name_;
    std::uint64_t game_id_ = 0;
    Color color_ = Color::White;
    Position server_pos_;                    // the game as the server has it (plus our sent moves)
    std::vector<std::string> server_moves_;  // UCI
    std::optional<SearchCallback> pending_;  // the GameController waits for the opponent's move
    std::vector<std::string> challengers_;

    BlockingQueue<Job> jobs_{256};
    std::jthread net_;  // last: started last, stopped first
};

}  // namespace chess

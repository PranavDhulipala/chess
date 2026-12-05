#pragma once
// GameService: the game server's logic, with no networking in it.
//
// Accounts, sessions, challenges and matchmaking, live games, move
// validation (with the rules core), authorization, idempotent moves, and
// persistence of finished games through track 12's GameRepository.
//
// Every operation returns a Response: the reply for the caller plus the
// Notices to push to other people (the opponent, spectators). The server
// delivers them; the service never touches a socket. That split makes the
// rules testable without a network, and keeps the lock short: nothing is
// sent while the service's mutex is held.
//
// Thread safety: every public member is safe to call from any thread (one
// mutex; the repository is only used under it).

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/game.hpp"
#include "net/auth.hpp"
#include "net/protocol.hpp"
#include "storage/outbox.hpp"
#include "storage/repository.hpp"

namespace chess::net {

// A push to some users (all their connections) and, if game_id != 0, to the
// game's spectators.
struct Notice {
    std::vector<std::string> users;
    GameNo game_id = 0;
    Message message;
};

struct Response {
    Message reply;
    std::vector<Notice> notices;
};

class GameService {
public:
    struct Options {
        std::chrono::seconds session_ttl{3600};
        int pbkdf2_iterations = 200'000;  // tests use a small number: it's slow on purpose
        SessionStore::Now clock = [] { return SessionStore::Clock::now(); };
        std::string event_name = "chess_server";  // GameRecord::event of stored games
    };

    // `repository` may be null (games are then not stored). Not owned.
    GameService(Options options, storage::GameRepository* repository);

    Response register_user(const std::string& user, const std::string& password);
    Response login(const std::string& user, const std::string& password);  // LoginOk or Error

    // The user behind a token (checks expiry).
    std::expected<std::string, ErrorCode> authenticate(const std::string& token);

    struct Resumed {
        LoginOk login;                  // the same token, with its remaining time
        std::vector<GameState> games;   // the user's games in progress
    };
    std::expected<Resumed, ErrorCode> resume(const std::string& token);

    Response challenge(const std::string& user, const std::string& opponent);
    Response submit_move(const std::string& user, const Move& move);
    Response resign(const std::string& user, GameNo game_id);

    std::optional<GameState> game(GameNo id);
    std::vector<GameState> live_games();
    std::vector<GameState> games_of(const std::string& user);

    // The game database (REST: /api/games). Empty / NotFound without a repository.
    std::expected<std::vector<storage::GameRecord>, std::string> history(int limit, int offset);
    std::expected<std::optional<storage::GameRecord>, std::string> archived_game(storage::GameId id);

    // Publishes pending outbox events ("game.saved") with `publish`; see
    // storage/outbox.hpp. Returns how many were delivered.
    std::expected<int, std::string> dispatch_outbox(const storage::Publisher& publish);

    // --- Track 12: lifecycle and health ---------------------------------------
    // Draining (graceful shutdown): games in progress continue, new games are
    // refused with ErrorCode::ShuttingDown.
    void begin_drain();
    bool draining() const;
    int live_game_count();
    // Ends every game still in progress as unfinished ("*", `reason`); each
    // is stored (with its outbox event) like any finished game. Returns the
    // GameOver pushes for the players.
    std::vector<Notice> abort_live_games(const std::string& reason);
    // The readiness probe of the database: a cheap query through the
    // repository, under the same lock the games use (so it also sees
    // contention). "no database" is healthy: games are just not stored.
    std::expected<std::string, std::string> check_database();

private:
    struct LiveGame {
        GameNo id = 0;
        std::string white;
        std::string black;
        Game game;
        std::string result = "*";
        std::string reason;
        bool over = false;
        // Idempotency: "<user>/<key>" -> the reply the first submission got.
        std::unordered_map<std::string, MoveOk> replies;
    };

    GameState snapshot(const LiveGame& g) const;
    // The rules part of submit_move. Caller holds the mutex.
    std::expected<MoveOk, Error> apply_move(LiveGame& g, const std::string& user, const Move& move);
    // Ends the game: stores it (the outbox event is written in the same
    // transaction) and returns the GameOver push. Caller holds the mutex.
    Notice finish(LiveGame& g, std::string result, std::string reason);
    LiveGame& start_game(const std::string& white, const std::string& black);

    Options options_;
    storage::GameRepository* repo_;
    SessionStore sessions_;

    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::string> accounts_;      // user -> password hash
    std::map<GameNo, std::unique_ptr<LiveGame>> games_;           // live and finished (this run)
    std::map<std::string, std::string> challenges_;              // challenger -> challenged
    std::optional<std::string> waiting_;                         // matchmaking: the one waiting
    GameNo next_game_ = 1;
    bool draining_ = false;
};

}  // namespace chess::net

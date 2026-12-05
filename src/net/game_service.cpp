#include "net/game_service.hpp"

#include <format>
#include <utility>

#include "core/notation.hpp"

namespace chess::net {

namespace {
std::pair<std::string, std::string> result_and_reason(const GameResult& r) {
    std::string score = "*";
    switch (r.outcome) {
    case chess::Outcome::WhiteWins: score = "1-0"; break;
    case chess::Outcome::BlackWins: score = "0-1"; break;
    case chess::Outcome::Draw: score = "1/2-1/2"; break;
    case chess::Outcome::Ongoing: break;
    }
    std::string text = to_string(r);  // "1-0 (checkmate)"
    const auto open = text.find('(');
    std::string reason = open == std::string::npos ? "" : text.substr(open + 1, text.size() - open - 2);
    return {score, reason};
}
}  // namespace

GameService::GameService(Options options, storage::GameRepository* repository)
    : options_(std::move(options)), repo_(repository), sessions_(options_.session_ttl, options_.clock) {}

Response GameService::register_user(const std::string& user, const std::string& password) {
    if (!valid_user_name(user)) return {make_error(ErrorCode::BadRequest, "user names are 1-32 of A-Z a-z 0-9 _ -"), {}};
    if (password.size() < 4 || password.size() > 1024) {
        return {make_error(ErrorCode::BadRequest, "passwords are 4 to 1024 characters"), {}};
    }
    {
        std::lock_guard lock(mutex_);
        if (accounts_.contains(user)) return {make_error(ErrorCode::UserExists, "that name is taken"), {}};
    }
    // The slow part (on purpose) runs without the lock.
    std::string hash = hash_password(password, options_.pbkdf2_iterations);
    std::lock_guard lock(mutex_);
    if (!accounts_.try_emplace(user, std::move(hash)).second) {
        return {make_error(ErrorCode::UserExists, "that name is taken"), {}};
    }
    return {Ok{}, {}};
}

Response GameService::login(const std::string& user, const std::string& password) {
    std::string hash;
    {
        std::lock_guard lock(mutex_);
        if (const auto it = accounts_.find(user); it != accounts_.end()) hash = it->second;
    }
    // Same error for "no such user" and "wrong password": don't tell an
    // attacker which user names exist. (A careful server also burns the same
    // time for an unknown user; we hash a dummy to do that.)
    static const std::string dummy = hash_password("dummy password", 1000);
    const bool ok = verify_password(password, hash.empty() ? dummy : hash) && !hash.empty();
    if (!ok) return {make_error(ErrorCode::AuthFailed, "wrong user name or password"), {}};
    const auto ttl = static_cast<std::uint32_t>(sessions_.ttl().count());
    return {LoginOk{user, sessions_.create(user), ttl}, {}};
}

std::expected<std::string, ErrorCode> GameService::authenticate(const std::string& token) {
    return sessions_.check(token);
}

std::expected<GameService::Resumed, ErrorCode> GameService::resume(const std::string& token) {
    auto user = sessions_.check(token);
    if (!user) return std::unexpected(user.error());
    Resumed r;
    r.login = LoginOk{*user, token, static_cast<std::uint32_t>(sessions_.ttl().count())};
    r.games = games_of(*user);
    return r;
}

GameState GameService::snapshot(const LiveGame& g) const {
    GameState s;
    s.game_id = g.id;
    s.white = g.white;
    s.black = g.black;
    s.fen = g.game.position().fen();
    for (const auto& m : g.game.moves()) s.moves.push_back(to_uci(m));
    s.result = g.result;
    return s;
}

GameService::LiveGame& GameService::start_game(const std::string& white, const std::string& black) {
    auto g = std::make_unique<LiveGame>();
    g->id = next_game_++;
    g->white = white;
    g->black = black;
    auto& ref = *g;
    games_.emplace(ref.id, std::move(g));
    return ref;
}

Response GameService::challenge(const std::string& user, const std::string& opponent) {
    std::lock_guard lock(mutex_);
    if (draining_) return {make_error(ErrorCode::ShuttingDown, "the server is shutting down: no new games"), {}};
    if (opponent.empty()) {
        // Matchmaking: pair with whoever is waiting (they get White), or wait.
        if (!waiting_ || *waiting_ == user) {
            waiting_ = user;
            return {Ok{}, {}};
        }
        const std::string other = *std::exchange(waiting_, std::nullopt);
        auto& g = start_game(other, user);
        return {Ok{}, {Notice{{g.white, g.black}, 0, snapshot(g)}}};
    }
    if (opponent == user) return {make_error(ErrorCode::BadRequest, "you can't challenge yourself"), {}};
    if (!accounts_.contains(opponent)) return {make_error(ErrorCode::NoSuchUser, "no user " + opponent), {}};
    // They already challenged us: accept, and the challenger plays White.
    if (const auto it = challenges_.find(opponent); it != challenges_.end() && it->second == user) {
        challenges_.erase(it);
        auto& g = start_game(opponent, user);
        return {Ok{}, {Notice{{g.white, g.black}, 0, snapshot(g)}}};
    }
    challenges_[user] = opponent;
    return {Ok{}, {Notice{{opponent}, 0, Challenge{user}}}};
}

Response GameService::submit_move(const std::string& user, const Move& move) {
    std::lock_guard lock(mutex_);
    const auto it = games_.find(move.game_id);
    if (it == games_.end()) return {make_error(ErrorCode::NoSuchGame, std::format("no game {}", move.game_id)), {}};
    LiveGame& g = *it->second;

    // Protocol v2: MovePlayed carries the move in SAN, which needs the
    // position *before* the move.
    std::string san;
    if (const auto parsed = parse_uci(g.game.position(), move.uci)) san = to_san(g.game.position(), *parsed);

    auto applied = apply_move(g, user, move);
    if (!applied) return {applied.error(), {}};
    const MoveOk ok = *applied;
    if (ok.duplicate) return {ok, {}};  // a retry: nothing new to tell anyone

    std::vector<Notice> notices;
    const auto [result, reason] = result_and_reason(g.game.result());
    notices.push_back(Notice{{g.white, g.black}, g.id, MovePlayed{g.id, ok.ply, to_uci(g.game.moves().back()), ok.fen, result, san}});
    if (result != "*") notices.push_back(finish(g, result, reason));
    return {ok, std::move(notices)};
}

std::expected<MoveOk, Error> GameService::apply_move(LiveGame& g, const std::string& user, const Move& move) {
    // BEGIN SOLUTION(track8): Authorize and apply a move: players only (NotYourGame); a repeated idempotency key returns the first reply with duplicate=true *before* the turn check; then GameIsOver, NotYourTurn (side to move vs. user), IllegalMove; remember the reply under "<user>/<key>".
    if (user != g.white && user != g.black) return std::unexpected(make_error(ErrorCode::NotYourGame, "you are not playing this game"));
    const std::string key = move.key.empty() ? std::string() : user + "/" + move.key;
    if (!key.empty()) {
        // Checked before the turn: after the first submission it is no longer
        // our turn, and the retry must still get the original answer.
        if (const auto seen = g.replies.find(key); seen != g.replies.end()) {
            MoveOk again = seen->second;
            again.duplicate = true;
            return again;
        }
    }
    if (g.over) return std::unexpected(make_error(ErrorCode::GameIsOver, "the game is over: " + g.result));
    const Color mover = user == g.white ? Color::White : Color::Black;
    if (g.game.position().side_to_move() != mover) return std::unexpected(make_error(ErrorCode::NotYourTurn, "it is not your turn"));
    if (!g.game.play_uci(move.uci)) return std::unexpected(make_error(ErrorCode::IllegalMove, "illegal move: " + move.uci));
    MoveOk ok{g.id, static_cast<std::uint32_t>(g.game.moves().size()), g.game.position().fen(), false};
    if (!key.empty()) g.replies.emplace(key, ok);
    return ok;
    // STUB (void)g; (void)user; (void)move;
    // STUB return std::unexpected(make_error(ErrorCode::Internal, "apply_move not implemented"));
    // END SOLUTION
}

Response GameService::resign(const std::string& user, GameNo game_id) {
    std::lock_guard lock(mutex_);
    const auto it = games_.find(game_id);
    if (it == games_.end()) return {make_error(ErrorCode::NoSuchGame, std::format("no game {}", game_id)), {}};
    LiveGame& g = *it->second;
    if (user != g.white && user != g.black) return {make_error(ErrorCode::NotYourGame, "you are not playing this game"), {}};
    if (g.over) return {make_error(ErrorCode::GameIsOver, "the game is over: " + g.result), {}};
    return {Ok{}, {finish(g, user == g.white ? "0-1" : "1-0", "resignation")}};
}

Notice GameService::finish(LiveGame& g, std::string result, std::string reason) {
    g.over = true;
    g.result = std::move(result);
    g.reason = std::move(reason);
    std::int64_t archive_id = 0;
    if (repo_) {
        storage::GameRecord record;
        record.white = g.white;
        record.black = g.black;
        record.event = options_.event_name;
        record.result = g.result;
        record.start_fen = g.game.start_position().fen();
        for (const auto& m : g.game.moves()) record.moves.push_back(to_uci(m));
        // add_game writes the game, its positions and a "game.saved" outbox
        // event in one transaction (track 12): nothing is half-stored.
        if (auto id = repo_->add_game(record)) archive_id = *id;
    }
    return Notice{{g.white, g.black}, g.id, GameOver{g.id, g.result, g.reason, archive_id}};
}

std::optional<GameState> GameService::game(GameNo id) {
    std::lock_guard lock(mutex_);
    const auto it = games_.find(id);
    if (it == games_.end()) return std::nullopt;
    return snapshot(*it->second);
}

std::vector<GameState> GameService::live_games() {
    std::lock_guard lock(mutex_);
    std::vector<GameState> out;
    for (const auto& [id, g] : games_) {
        if (!g->over) out.push_back(snapshot(*g));
    }
    return out;
}

std::vector<GameState> GameService::games_of(const std::string& user) {
    std::lock_guard lock(mutex_);
    std::vector<GameState> out;
    for (const auto& [id, g] : games_) {
        if (!g->over && (g->white == user || g->black == user)) out.push_back(snapshot(*g));
    }
    return out;
}

std::expected<std::vector<storage::GameRecord>, std::string> GameService::history(int limit, int offset) {
    std::lock_guard lock(mutex_);
    if (!repo_) return std::vector<storage::GameRecord>{};
    auto games = repo_->list_games(limit, offset);
    if (!games) return std::unexpected(games.error().what());
    return std::move(*games);
}

std::expected<std::optional<storage::GameRecord>, std::string> GameService::archived_game(storage::GameId id) {
    std::lock_guard lock(mutex_);
    if (!repo_) return std::optional<storage::GameRecord>{};
    auto game = repo_->get_game(id);
    if (!game) return std::unexpected(game.error().what());
    return std::move(*game);
}

std::expected<int, std::string> GameService::dispatch_outbox(const storage::Publisher& publish) {
    std::lock_guard lock(mutex_);
    if (!repo_) return 0;
    storage::OutboxDispatcher dispatcher(*repo_, publish);
    auto n = dispatcher.dispatch_once();
    if (!n) return std::unexpected(n.error().what());
    return *n;
}

void GameService::begin_drain() {
    std::lock_guard lock(mutex_);
    draining_ = true;
    waiting_.reset();  // nobody will be paired any more
    challenges_.clear();
}

bool GameService::draining() const {
    std::lock_guard lock(mutex_);
    return draining_;
}

int GameService::live_game_count() {
    std::lock_guard lock(mutex_);
    int n = 0;
    for (const auto& [id, g] : games_) n += g->over ? 0 : 1;
    return n;
}

std::vector<Notice> GameService::abort_live_games(const std::string& reason) {
    std::lock_guard lock(mutex_);
    std::vector<Notice> notices;
    for (auto& [id, g] : games_) {
        if (!g->over) notices.push_back(finish(*g, "*", reason));
    }
    return notices;
}

std::expected<std::string, std::string> GameService::check_database() {
    std::lock_guard lock(mutex_);
    if (!repo_) return std::string("no database (games are not stored)");
    auto s = repo_->stats();
    if (!s) return std::unexpected(s.error().what());
    return std::format("{} games, {} outbox events pending, schema v{}", s->games, s->pending_events, s->schema_version);
}

}  // namespace chess::net

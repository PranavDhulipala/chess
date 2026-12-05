// Track 8: accounts, sessions, rate limiting, backoff, discovery bookkeeping
// and the game rules of the server: all without a network.

#include <gtest/gtest.h>

#include <set>

#include "net/auth.hpp"
#include "net/discovery.hpp"
#include "net/game_service.hpp"
#include "net/resilience.hpp"
#include "storage/sqlite_repository.hpp"

namespace chess::net {
namespace {

using namespace std::chrono_literals;

// --- passwords and sessions ----------------------------------------------------

TEST(NetAuth, HashVerifies) {
    const auto h = hash_password("correct horse", 1000);
    EXPECT_TRUE(h.starts_with("pbkdf2-sha256$1000$")) << h;
    EXPECT_TRUE(verify_password("correct horse", h));
    EXPECT_FALSE(verify_password("correct horsf", h));
    EXPECT_FALSE(verify_password("", h));
}

TEST(NetAuth, SaltMakesEveryHashDifferent) {
    EXPECT_NE(hash_password("same", 1000), hash_password("same", 1000));
}

TEST(NetAuth, StoredParametersAreUsed) {
    // An old hash with fewer iterations still verifies after the default changes.
    const auto old = hash_password("pw", 10);
    EXPECT_TRUE(verify_password("pw", old));
}

TEST(NetAuth, MalformedHashesNeverVerify) {
    for (const char* bad : {"", "plain", "pbkdf2-sha256$x$00$00", "md5$1$00$00", "pbkdf2-sha256$1000$zz$00",
                            "pbkdf2-sha256$1000$00$0011", "pbkdf2-sha256$0$00$" "0000000000000000000000000000000000000000000000000000000000000000"}) {
        EXPECT_FALSE(verify_password("pw", bad)) << bad;
    }
}

TEST(NetAuth, RandomTokensAreUnique) {
    std::set<std::string> tokens;
    for (int i = 0; i < 1000; ++i) tokens.insert(random_hex(32));
    EXPECT_EQ(tokens.size(), 1000u);
    EXPECT_EQ(random_hex(32).size(), 64u);
}

TEST(NetAuth, UserNames) {
    EXPECT_TRUE(valid_user_name("alice_92-x"));
    EXPECT_FALSE(valid_user_name(""));
    EXPECT_FALSE(valid_user_name("bob smith"));
    EXPECT_FALSE(valid_user_name("x'; DROP TABLE"));
    EXPECT_FALSE(valid_user_name(std::string(33, 'a')));
}

TEST(NetAuth, SessionsExpire) {
    auto now = SessionStore::Clock::time_point{} + 1h;
    SessionStore sessions(60s, [&] { return now; });
    const auto token = sessions.create("alice");
    EXPECT_EQ(sessions.check(token), "alice");
    now += 59s;
    EXPECT_EQ(sessions.check(token), "alice");
    now += 1s;
    EXPECT_EQ(sessions.check(token).error(), ErrorCode::SessionExpired);
    EXPECT_EQ(sessions.check(token).error(), ErrorCode::NotAuthenticated);  // forgotten
    EXPECT_EQ(sessions.check("made-up").error(), ErrorCode::NotAuthenticated);
    const auto t2 = sessions.create("bob");
    sessions.revoke(t2);
    EXPECT_EQ(sessions.check(t2).error(), ErrorCode::NotAuthenticated);
}

// --- token bucket and backoff ---------------------------------------------------

TEST(NetRateLimit, BurstThenSteadyRate) {
    const auto t0 = TokenBucket::Clock::time_point{} + 1h;
    TokenBucket bucket(10.0, 5.0, t0);  // 10/s, bursts of 5
    for (int i = 0; i < 5; ++i) EXPECT_TRUE(bucket.try_take(t0)) << i;
    EXPECT_FALSE(bucket.try_take(t0));
    EXPECT_FALSE(bucket.try_take(t0 + 50ms));  // half a token
    EXPECT_TRUE(bucket.try_take(t0 + 100ms));  // one token refilled
    EXPECT_FALSE(bucket.try_take(t0 + 100ms));
    // A long pause refills up to the burst, not beyond.
    const auto later = t0 + 1h;
    int taken = 0;
    while (bucket.try_take(later)) ++taken;
    EXPECT_EQ(taken, 5);
}

TEST(NetRateLimit, TimeGoingBackwardsIsHarmless) {
    const auto t0 = TokenBucket::Clock::time_point{} + 1h;
    TokenBucket bucket(1.0, 1.0, t0);
    EXPECT_TRUE(bucket.try_take(t0));
    EXPECT_FALSE(bucket.try_take(t0 - 10s));
    EXPECT_FALSE(bucket.try_take(t0 + 500ms));
    EXPECT_TRUE(bucket.try_take(t0 + 1s));
}

TEST(NetBackoff, ExponentialWithoutJitter) {
    Backoff b({100ms, 1000ms, 2.0, 0.0});
    EXPECT_EQ(b.next(), 100ms);
    EXPECT_EQ(b.next(), 200ms);
    EXPECT_EQ(b.next(), 400ms);
    EXPECT_EQ(b.next(), 800ms);
    EXPECT_EQ(b.next(), 1000ms);  // capped
    EXPECT_EQ(b.next(), 1000ms);
    EXPECT_EQ(b.attempts(), 6);
    b.reset();
    EXPECT_EQ(b.next(), 100ms);
}

TEST(NetBackoff, FullJitterStaysInRangeAndSpreads) {
    Backoff b({100ms, 10'000ms, 2.0, 1.0}, 42);
    std::set<long long> distinct;
    for (int attempt = 0; attempt < 6; ++attempt) {
        const auto d = b.next();
        const long long cap = 100LL << attempt;
        EXPECT_GE(d.count(), 0);
        EXPECT_LE(d.count(), cap);
    }
    // Many clients after the same outage: their delays differ.
    for (std::uint64_t seed = 0; seed < 50; ++seed) {
        Backoff c({1000ms, 10'000ms, 2.0, 1.0}, seed);
        distinct.insert(c.next().count());
    }
    EXPECT_GT(distinct.size(), 40u);
}

// --- discovery bookkeeping -----------------------------------------------------

TEST(NetDiscovery, AnnouncementRoundTrip) {
    const Announcement a{"abc123", 7, 7878, true, "Club server #2"};
    auto back = parse_announcement(encode_announcement(a));
    ASSERT_TRUE(back);
    EXPECT_EQ(*back, a);
}

TEST(NetDiscovery, GarbageIsIgnored) {
    for (const char* bad : {"", "hello", "CHESSCPP/2 a 1 7878 0 x", "CHESSCPP/1 a x 7878 0 x", "CHESSCPP/1 a 1 0 0 x",
                            "CHESSCPP/1 a 1 70000 0 x", "CHESSCPP/1 a 1 7878 2 x", "CHESSCPP/1 a 1 7878 0"}) {
        EXPECT_FALSE(parse_announcement(bad)) << bad;
    }
}

TEST(NetDiscovery, DuplicatesReorderingAndExpiry) {
    const auto t0 = DiscoveryTable::Clock::time_point{} + 1h;
    DiscoveryTable table(3s);
    EXPECT_TRUE(table.on_announcement({"A", 1, 7000, false, "alpha"}, "10.0.0.1", t0));
    EXPECT_FALSE(table.on_announcement({"A", 1, 7000, false, "alpha"}, "10.0.0.1", t0));  // duplicate
    EXPECT_TRUE(table.on_announcement({"A", 3, 7001, false, "alpha"}, "10.0.0.1", t0 + 1s));
    EXPECT_FALSE(table.on_announcement({"A", 2, 7000, false, "alpha"}, "10.0.0.1", t0 + 1s));  // late, stale
    EXPECT_TRUE(table.on_announcement({"B", 1, 7000, true, "beta"}, "10.0.0.2", t0 + 1s));
    EXPECT_EQ(table.duplicates(), 1);
    EXPECT_EQ(table.stale(), 1);

    auto servers = table.servers(t0 + 2s);
    ASSERT_EQ(servers.size(), 2u);
    EXPECT_EQ(servers[0].announcement.name, "alpha");
    EXPECT_EQ(servers[0].announcement.port, 7001);  // the stale 7000 did not win
    // A lost announcement or two doesn't make a server disappear; silence does.
    EXPECT_EQ(table.servers(t0 + 4s).size(), 2u);
    EXPECT_TRUE(table.on_announcement({"A", 4, 7001, false, "alpha"}, "10.0.0.1", t0 + 4s));
    servers = table.servers(t0 + 6s);
    ASSERT_EQ(servers.size(), 1u);
    EXPECT_EQ(servers[0].announcement.name, "alpha");
}

// --- GameService ----------------------------------------------------------------

class GameServiceTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto r = storage::SqliteRepository::open(":memory:");
        ASSERT_TRUE(r);
        repo = std::move(*r);
        GameService::Options o;
        o.pbkdf2_iterations = 1000;
        o.session_ttl = 60s;
        o.clock = [this] { return now; };
        service = std::make_unique<GameService>(o, repo.get());
        for (const char* u : {"alice", "bob", "carol"}) ASSERT_TRUE(std::holds_alternative<Ok>(service->register_user(u, "pw-1234").reply));
    }

    std::string token(const std::string& user) {
        auto r = service->login(user, "pw-1234");
        return std::get<LoginOk>(r.reply).token;
    }

    static ErrorCode error_of(const Response& r) {
        const auto* e = std::get_if<Error>(&r.reply);
        return e ? e->error_code() : ErrorCode{};
    }

    GameNo start(const std::string& white, const std::string& black) {
        EXPECT_TRUE(std::holds_alternative<Ok>(service->challenge(white, black).reply));
        auto r = service->challenge(black, white);
        EXPECT_EQ(r.notices.size(), 1u);
        const auto& state = std::get<GameState>(r.notices.at(0).message);
        EXPECT_EQ(state.white, white);
        return state.game_id;
    }

    SessionStore::Clock::time_point now = SessionStore::Clock::time_point{} + 1h;
    std::unique_ptr<storage::SqliteRepository> repo;
    std::unique_ptr<GameService> service;
};

TEST_F(GameServiceTest, RegisterAndLogin) {
    EXPECT_EQ(error_of(service->register_user("alice", "other")), ErrorCode::UserExists);
    EXPECT_EQ(error_of(service->register_user("bad name", "pw-1234")), ErrorCode::BadRequest);
    EXPECT_EQ(error_of(service->register_user("dave", "pw")), ErrorCode::BadRequest);  // too short
    EXPECT_EQ(error_of(service->login("alice", "wrong")), ErrorCode::AuthFailed);
    EXPECT_EQ(error_of(service->login("nobody", "pw-1234")), ErrorCode::AuthFailed);  // same error: no user enumeration
    const auto t = token("alice");
    EXPECT_EQ(service->authenticate(t), "alice");
}

TEST_F(GameServiceTest, SessionsExpireAndResumeFails) {
    const auto t = token("alice");
    ASSERT_TRUE(service->resume(t));
    now += 61s;
    EXPECT_EQ(service->authenticate(t).error(), ErrorCode::SessionExpired);
    EXPECT_FALSE(service->resume(t));
}

TEST_F(GameServiceTest, Matchmaking) {
    EXPECT_TRUE(service->challenge("alice", "").notices.empty());  // waiting
    EXPECT_TRUE(service->challenge("alice", "").notices.empty());  // still waiting, not paired with herself
    auto r = service->challenge("bob", "");
    ASSERT_EQ(r.notices.size(), 1u);
    const auto& g = std::get<GameState>(r.notices[0].message);
    EXPECT_EQ(g.white, "alice");
    EXPECT_EQ(g.black, "bob");
    EXPECT_EQ((std::vector<std::string>{"alice", "bob"}), r.notices[0].users);
}

TEST_F(GameServiceTest, ChallengesNotifyAndAccept) {
    auto r = service->challenge("alice", "bob");
    ASSERT_EQ(r.notices.size(), 1u);
    EXPECT_EQ(r.notices[0].users, std::vector<std::string>{"bob"});
    EXPECT_EQ(std::get<Challenge>(r.notices[0].message).opponent, "alice");
    EXPECT_EQ(error_of(service->challenge("alice", "zed")), ErrorCode::NoSuchUser);
    EXPECT_EQ(error_of(service->challenge("alice", "alice")), ErrorCode::BadRequest);
    const auto id = start("carol", "bob");
    EXPECT_TRUE(service->game(id));
    EXPECT_EQ(service->games_of("bob").size(), 1u);
}

TEST_F(GameServiceTest, OnlyTheSideToMoveMayMove) {
    const auto id = start("alice", "bob");
    EXPECT_EQ(error_of(service->submit_move("bob", {id, "e7e5", ""})), ErrorCode::NotYourTurn);
    EXPECT_EQ(error_of(service->submit_move("carol", {id, "e2e4", ""})), ErrorCode::NotYourGame);
    EXPECT_EQ(error_of(service->submit_move("alice", {id, "e2e5", ""})), ErrorCode::IllegalMove);
    EXPECT_EQ(error_of(service->submit_move("alice", {id, "nonsense", ""})), ErrorCode::IllegalMove);
    EXPECT_EQ(error_of(service->submit_move("alice", {999, "e2e4", ""})), ErrorCode::NoSuchGame);
    auto ok = service->submit_move("alice", {id, "e2e4", ""});
    ASSERT_TRUE(std::holds_alternative<MoveOk>(ok.reply));
    EXPECT_EQ(std::get<MoveOk>(ok.reply).ply, 1u);
    ASSERT_EQ(ok.notices.size(), 1u);
    EXPECT_EQ(ok.notices[0].game_id, id);  // spectators get it too
    EXPECT_EQ(std::get<MovePlayed>(ok.notices[0].message).uci, "e2e4");
    EXPECT_EQ(error_of(service->submit_move("alice", {id, "d2d4", ""})), ErrorCode::NotYourTurn);
}

TEST_F(GameServiceTest, RepeatedIdempotencyKeyPlaysOnce) {
    const auto id = start("alice", "bob");
    auto first = service->submit_move("alice", {id, "e2e4", "key-1"});
    auto retry = service->submit_move("alice", {id, "e2e4", "key-1"});
    ASSERT_TRUE(std::holds_alternative<MoveOk>(retry.reply)) << "the retry must not fail with NotYourTurn";
    const auto& a = std::get<MoveOk>(first.reply);
    const auto& b = std::get<MoveOk>(retry.reply);
    EXPECT_FALSE(a.duplicate);
    EXPECT_TRUE(b.duplicate);
    EXPECT_EQ(a.ply, b.ply);
    EXPECT_EQ(a.fen, b.fen);
    EXPECT_TRUE(retry.notices.empty());  // nobody hears about the move twice
    EXPECT_EQ(service->game(id)->moves.size(), 1u);
    // Keys belong to a user: bob's "key-1" is a different key.
    EXPECT_FALSE(std::get<MoveOk>(service->submit_move("bob", {id, "e7e5", "key-1"}).reply).duplicate);
}

TEST_F(GameServiceTest, CheckmateIsStoredWithAnOutboxEvent) {
    const auto id = start("alice", "bob");
    for (const auto& [user, uci] : std::vector<std::pair<std::string, std::string>>{
             {"alice", "f2f3"}, {"bob", "e7e5"}, {"alice", "g2g4"}}) {
        ASSERT_TRUE(std::holds_alternative<MoveOk>(service->submit_move(user, {id, uci, ""}).reply)) << uci;
    }
    auto mate = service->submit_move("bob", {id, "d8h4", ""});
    ASSERT_EQ(mate.notices.size(), 2u);
    EXPECT_EQ(std::get<MovePlayed>(mate.notices[0].message).result, "0-1");
    const auto& over = std::get<GameOver>(mate.notices[1].message);
    EXPECT_EQ(over.result, "0-1");
    EXPECT_EQ(over.reason, "checkmate");
    ASSERT_GT(over.archive_id, 0);

    auto stored = repo->get_game(over.archive_id);
    ASSERT_TRUE(stored && *stored);
    EXPECT_EQ((*stored)->moves, (std::vector<std::string>{"f2f3", "e7e5", "g2g4", "d8h4"}));
    EXPECT_EQ((*stored)->white, "alice");

    EXPECT_EQ(error_of(service->submit_move("alice", {id, "a2a3", ""})), ErrorCode::GameIsOver);
    EXPECT_TRUE(service->live_games().empty());

    // The outbox: written with the game, published later, at least once.
    std::vector<storage::OutboxEvent> published;
    auto n = service->dispatch_outbox([&](const storage::OutboxEvent& e) {
        published.push_back(e);
        return true;
    });
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 1);
    ASSERT_EQ(published.size(), 1u);
    EXPECT_EQ(published[0].topic, "game.saved");
    EXPECT_EQ(*service->dispatch_outbox([](const storage::OutboxEvent&) { return true; }), 0);
}

TEST_F(GameServiceTest, Resignation) {
    const auto id = start("alice", "bob");
    EXPECT_EQ(error_of(service->resign("carol", id)), ErrorCode::NotYourGame);
    auto r = service->resign("bob", id);
    ASSERT_EQ(r.notices.size(), 1u);
    EXPECT_EQ(std::get<GameOver>(r.notices[0].message).result, "1-0");
    EXPECT_EQ(error_of(service->resign("alice", id)), ErrorCode::GameIsOver);
    auto history = service->history(10, 0);
    ASSERT_TRUE(history);
    ASSERT_EQ(history->size(), 1u);
    EXPECT_EQ(history->front().result, "1-0");
}

}  // namespace
}  // namespace chess::net

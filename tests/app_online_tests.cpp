// OnlineGameController (track 7 meets track 8): two app "windows", each a
// GameController + OnlineGameController, play each other through a real
// chess_server on 127.0.0.1 (port 0), over TCP and over TLS.

#include "net_test_support.hpp"

#include <gtest/gtest.h>

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>

#include "app/game_controller.hpp"
#include "app/online_game_controller.hpp"
#include "app/switchable_engine.hpp"
#include "core/notation.hpp"

namespace {

using namespace chess;
using namespace std::chrono_literals;

// The owner thread's executor: any thread posts, the test thread runs the
// tasks while it waits (as the Qt event loop would).
class QueueExecutor final : public Executor {
public:
    void post(Task task) override {
        std::lock_guard lock(mutex_);
        tasks_.push_back(std::move(task));
        cv_.notify_all();
    }
    void post_after(std::chrono::milliseconds, Task task) override { post(std::move(task)); }

    // Runs tasks until `done()` holds or the time is up.
    template <typename Pred>
    bool pump_until(Pred done, std::chrono::milliseconds timeout = 10s) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!done()) {
            Task task;
            {
                std::unique_lock lock(mutex_);
                if (!cv_.wait_until(lock, deadline, [&] { return !tasks_.empty(); })) return done();
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
            task();
        }
        return true;
    }
    void pump_for(std::chrono::milliseconds d) {
        pump_until([] { return false; }, d);
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Task> tasks_;
};

// A coach that answers at once with the first legal move.
class InstantEngine final : public IEngine {
public:
    void search_async(SearchRequest request, SearchCallback done) override {
        const auto pos = Position::from_fen(request.fen);
        SearchResult r;
        if (pos && !pos->legal_moves().empty()) {
            r.bestmove = to_uci(pos->legal_moves().front());
            r.lines.push_back({.depth = 1, .multipv = 1, .score = Score::cp(0), .pv = {r.bestmove}});
        }
        done(std::move(r));
    }
    void stop() override {}
    void cancel_pending() override {}
};

struct Recorder final : OnlineListener {
    void online_state_changed(OnlineState s) override { states.push_back(s); }
    void online_message(const std::string& text) override { messages.push_back(text); }
    void online_challenged(const std::string& by) override { challenged_by.push_back(by); }
    void online_game_starting() override { ++starts; }
    void online_game_over(const std::string& r, const std::string& why) override {
        result = r;
        reason = why;
    }
    std::string all_messages() const {
        std::string out;
        for (const auto& m : messages) out += m + "\n";
        return out;
    }
    std::vector<OnlineState> states;
    std::vector<std::string> messages;
    std::vector<std::string> challenged_by;
    int starts = 0;
    std::string result, reason;
};

// One app instance: what MainWindow wires together, minus Qt.
struct App {
    explicit App(QueueExecutor& executor)
        : game(player, coach, executor, clock), online(game, executor, fast_options()) {
        online.add_listener(&events);
        events_hook.app = this;
        online.add_listener(&events_hook);
    }
    static OnlineGameController::Options fast_options() {
        OnlineGameController::Options o;
        o.connect_timeout = 2s;
        o.poll = 5ms;
        return o;
    }
    // Like the window: point the player engine at the online opponent.
    struct Hook final : OnlineListener {
        void online_game_starting() override { app->player.set_target(&app->online.opponent()); }
        App* app = nullptr;
    };

    SwitchableEngine player;
    InstantEngine coach;
    SteadyClock clock;
    GameController game;
    OnlineGameController online;
    Recorder events;
    Hook events_hook;
};

OnlineSettings settings_for(const net::test::TestServer& ts, const std::string& user) {
    OnlineSettings s;
    s.host = "127.0.0.1";
    s.port = ts.port();
    s.user = user;
    s.password = "password-" + user;
    s.create_account = true;
    return s;
}

bool play(App& app, std::string_view uci) {
    const auto m = parse_uci(app.game.game().position(), uci);
    return m && app.game.play(*m);
}

std::vector<std::string> uci_moves(const Game& g) {
    std::vector<std::string> out;
    for (const Move& m : g.moves()) out.push_back(to_uci(m));
    return out;
}

// alice challenges bob, bob accepts: alice is White.
void start(QueueExecutor& ex, App& alice, App& bob) {
    alice.online.seek("bob");
    ASSERT_TRUE(ex.pump_until([&] { return !bob.online.challenges().empty(); })) << bob.events.all_messages();
    EXPECT_EQ(bob.online.challenges().front(), "alice");
    bob.online.seek("alice");
    ASSERT_TRUE(ex.pump_until([&] { return alice.online.in_game() && bob.online.in_game(); }))
        << alice.events.all_messages() << bob.events.all_messages();
}

class OnlineTest : public ::testing::Test {
protected:
    void connect_both() {
        alice.online.connect(settings_for(ts, "alice"));
        bob.online.connect(settings_for(ts, "bob"));
        ASSERT_TRUE(ex.pump_until([&] {
            return alice.online.state() == OnlineState::LoggedIn && bob.online.state() == OnlineState::LoggedIn;
        })) << alice.events.all_messages() << bob.events.all_messages();
    }

    net::test::TestServer ts;
    QueueExecutor ex;
    App alice{ex};
    App bob{ex};
};

TEST_F(OnlineTest, LogsInAndReportsTheStateChanges) {
    connect_both();
    EXPECT_EQ(alice.online.user(), "alice");
    ASSERT_GE(alice.events.states.size(), 2u);
    EXPECT_EQ(alice.events.states[0], OnlineState::Connecting);
    EXPECT_EQ(alice.events.states[1], OnlineState::LoggedIn);
}

TEST_F(OnlineTest, PlaysAGameThroughTheServerToCheckmate) {
    connect_both();
    start(ex, alice, bob);
    EXPECT_EQ(alice.online.color(), Color::White);
    EXPECT_EQ(bob.online.color(), Color::Black);
    EXPECT_EQ(alice.online.opponent_name(), "bob");
    EXPECT_EQ(alice.events.starts, 1);
    EXPECT_EQ(alice.game.state(), GameState::PlayerToMove);  // White: alice moves first
    EXPECT_EQ(bob.game.state(), GameState::EngineThinking);  // bob waits for alice's move

    // Fool's mate is too short to be fun; the scholar's mate it is.
    const std::vector<std::string> moves{"e2e4", "e7e5", "f1c4", "b8c6", "d1h5", "g8f6", "h5f7"};
    for (std::size_t i = 0; i < moves.size(); ++i) {
        App& mover = i % 2 == 0 ? alice : bob;
        App& other = i % 2 == 0 ? bob : alice;
        ASSERT_TRUE(ex.pump_until([&] { return mover.game.my_turn(); })) << "ply " << i;
        ASSERT_TRUE(play(mover, moves[i])) << moves[i];
        // The other side sees it as "the engine's" move.
        ASSERT_TRUE(ex.pump_until([&] { return other.game.game().moves().size() == i + 1; }))
            << "ply " << i << " state " << to_string(other.game.state()) << '\n'
            << alice.events.all_messages() << bob.events.all_messages();
    }
    // The mating move went to the server too (sent on position_changed, not
    // on a search request), so both boards and the server agree.
    ASSERT_TRUE(ex.pump_until([&] { return !alice.events.result.empty() && !bob.events.result.empty(); }));
    EXPECT_EQ(uci_moves(alice.game.game()), moves);
    EXPECT_EQ(uci_moves(bob.game.game()), moves);
    EXPECT_EQ(alice.game.state(), GameState::GameOver);
    EXPECT_EQ(bob.game.state(), GameState::GameOver);
    EXPECT_EQ(bob.game.end().outcome, Outcome::WhiteWins);
    EXPECT_EQ(bob.game.end().ending, Ending::Checkmate);
    EXPECT_EQ(alice.events.result, "1-0");
    EXPECT_EQ(alice.online.state(), OnlineState::LoggedIn);  // ready for another game
}

TEST_F(OnlineTest, ResigningEndsTheGameOnBothBoards) {
    connect_both();
    start(ex, alice, bob);
    ASSERT_TRUE(play(alice, "d2d4"));
    ASSERT_TRUE(ex.pump_until([&] { return bob.game.my_turn(); }));
    bob.online.resign();
    EXPECT_EQ(bob.game.state(), GameState::GameOver);
    ASSERT_TRUE(ex.pump_until([&] { return alice.game.state() == GameState::GameOver; }));
    EXPECT_EQ(alice.game.end().outcome, Outcome::WhiteWins);
    EXPECT_EQ(alice.game.end().ending, Ending::Resignation);
    ASSERT_TRUE(ex.pump_until([&] { return !alice.events.result.empty(); }));
    EXPECT_EQ(alice.events.result, "1-0");
}

TEST_F(OnlineTest, MatchmakingPairsTwoSeekers) {
    connect_both();
    alice.online.seek();
    bob.online.seek();
    ASSERT_TRUE(ex.pump_until([&] { return alice.online.in_game() && bob.online.in_game(); }))
        << alice.events.all_messages() << bob.events.all_messages();
    EXPECT_NE(alice.online.color(), bob.online.color());
    EXPECT_EQ(alice.online.game_id(), bob.online.game_id());
}

TEST_F(OnlineTest, AWrongPasswordIsReportedAndLeavesUsOffline) {
    connect_both();  // creates the accounts
    App eve{ex};
    auto s = settings_for(ts, "alice");
    s.password = "wrong";
    s.create_account = false;
    eve.online.connect(s);
    ASSERT_TRUE(ex.pump_until([&] { return eve.events.states.size() >= 2; }));
    EXPECT_EQ(eve.online.state(), OnlineState::Offline);
    EXPECT_NE(eve.events.all_messages().find("Cannot log in"), std::string::npos) << eve.events.all_messages();
}

TEST_F(OnlineTest, NoServerMeansAClearErrorNotAHang) {
    App lonely{ex};
    OnlineSettings s;
    s.port = "1";  // nothing listens there
    s.user = "nobody";
    s.password = "x";
    lonely.online.connect(s);
    ASSERT_TRUE(ex.pump_until([&] { return lonely.events.states.size() >= 2; }, 30s));
    EXPECT_EQ(lonely.online.state(), OnlineState::Offline);
    EXPECT_NE(lonely.events.all_messages().find("Cannot connect"), std::string::npos) << lonely.events.all_messages();
}

TEST_F(OnlineTest, TheOpponentEngineRefusesWithoutAGame) {
    std::optional<SearchOutcome> got;
    alice.online.opponent().search_async({.fen = Position::start().fen()}, [&](SearchOutcome o) { got = std::move(o); });
    ASSERT_TRUE(got.has_value());
    EXPECT_FALSE(got->has_value());
}

TEST_F(OnlineTest, DestroyingTheControllerMidGameIsClean) {
    connect_both();
    start(ex, alice, bob);
    ASSERT_TRUE(play(alice, "e2e4"));
    {
        App carol{ex};  // and one that is still connecting when it dies
        carol.online.connect(settings_for(ts, "carol"));
    }
    ex.pump_for(50ms);  // tasks posted by the dead controller are dropped
    SUCCEED();
}

TEST(OnlineTlsTest, PlaysOverTlsWithTheServersCaFile) {
    net::ServerOptions so;
    so.tls = net::TlsServerConfig{net::test::test_pki().server.cert_pem, net::test::test_pki().server.key_pem};
    net::test::TestServer ts(std::move(so));
    const auto dir = std::filesystem::temp_directory_path() / "chesscpp_app_online_tls";
    std::filesystem::create_directories(dir);
    const auto ca_file = dir / "ca.pem";
    std::ofstream(ca_file, std::ios::binary) << net::test::test_pki().ca.cert_pem;

    QueueExecutor ex;
    App alice{ex}, bob{ex};
    auto tls_settings = [&](const std::string& user) {
        auto s = settings_for(ts, user);
        s.port = std::to_string(ts.server->tls_port());
        s.tls = true;
        s.ca_file = ca_file.string();
        return s;
    };
    alice.online.connect(tls_settings("alice"));
    bob.online.connect(tls_settings("bob"));
    ASSERT_TRUE(ex.pump_until([&] {
        return alice.online.state() == OnlineState::LoggedIn && bob.online.state() == OnlineState::LoggedIn;
    })) << alice.events.all_messages() << bob.events.all_messages();
    start(ex, alice, bob);
    ASSERT_TRUE(play(alice, "e2e4"));
    ASSERT_TRUE(ex.pump_until([&] { return bob.game.game().moves().size() == 1; }));

    // A CA file that does not exist is reported before connecting.
    App eve{ex};
    auto bad = tls_settings("eve");
    bad.ca_file = (dir / "missing.pem").string();
    eve.online.connect(bad);
    ASSERT_TRUE(ex.pump_until([&] { return eve.events.states.size() >= 2; }));
    EXPECT_NE(eve.events.all_messages().find("CA file"), std::string::npos) << eve.events.all_messages();
}

}  // namespace

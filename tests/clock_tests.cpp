// Track 7: chess clocks (with an injected clock source) and undo/redo commands.

#include <gtest/gtest.h>

#include "app/clock.hpp"
#include "app/commands.hpp"
#include "app/settings.hpp"
#include "core/notation.hpp"

#include <map>

using namespace chess;
using namespace std::chrono_literals;

TEST(Clock, RunsOnlyForTheSideToMove) {
    ManualClock t;
    ChessClock c({5min, 3s}, t);
    c.start(Color::White);
    t.advance(10s);
    EXPECT_EQ(c.remaining(Color::White), 5min - 10s);
    EXPECT_EQ(c.remaining(Color::Black), 5min);
}

TEST(Clock, PressAddsIncrementAndSwitches) {
    ManualClock t;
    ChessClock c({5min, 3s}, t);
    c.start(Color::White);
    t.advance(10s);
    c.press();
    EXPECT_EQ(c.remaining(Color::White), 5min - 10s + 3s);
    EXPECT_EQ(c.active(), Color::Black);
    t.advance(1s);
    EXPECT_EQ(c.remaining(Color::Black), 5min - 1s);
    EXPECT_EQ(c.remaining(Color::White), 5min - 7s);  // White's clock is stopped
}

TEST(Clock, PauseStopsTime) {
    ManualClock t;
    ChessClock c({1min, 0s}, t);
    c.start(Color::White);
    t.advance(5s);
    c.pause();
    t.advance(1h);
    EXPECT_EQ(c.remaining(Color::White), 55s);
    c.resume();
    t.advance(5s);
    EXPECT_EQ(c.remaining(Color::White), 50s);
}

TEST(Clock, FlagFalls) {
    ManualClock t;
    ChessClock c({1min, 0s}, t);
    c.start(Color::Black);
    t.advance(59s);
    EXPECT_FALSE(c.flagged(Color::Black));
    t.advance(1s);
    EXPECT_TRUE(c.flagged(Color::Black));
    EXPECT_FALSE(c.flagged(Color::White));
}

TEST(Clock, DisabledClockNeverFlags) {
    ManualClock t;
    ChessClock c({}, t);
    c.start(Color::White);
    t.advance(10h);
    EXPECT_FALSE(c.flagged(Color::White));
    EXPECT_FALSE(c.running());
}

TEST(Clock, Format) {
    EXPECT_EQ(format_clock(5min), "5:00");
    EXPECT_EQ(format_clock(61s), "1:01");
    EXPECT_EQ(format_clock(1h + 2min + 3s), "1:02:03");
    EXPECT_EQ(format_clock(9300ms), "0:09.3");
    EXPECT_EQ(format_clock(-5s), "0:00.0");
}

namespace {
Move uci(const Game& g, std::string_view s) { return *parse_uci(g.position(), s); }
}  // namespace

TEST(Commands, UndoRedoMoves) {
    GameRecord r{Game(), {}, {}};
    CommandHistory h;
    EXPECT_TRUE(h.execute(std::make_unique<MoveCommand>(uci(r.game, "e2e4")), r));
    EXPECT_TRUE(h.execute(std::make_unique<MoveCommand>(uci(r.game, "e7e5")), r));
    ASSERT_EQ(r.notes.size(), 2u);
    EXPECT_EQ(r.notes[0].san, "e4");
    EXPECT_TRUE(h.undo(r));
    EXPECT_EQ(r.game.moves().size(), 1u);
    EXPECT_EQ(r.notes.size(), 1u);
    EXPECT_TRUE(h.can_redo());
    EXPECT_TRUE(h.redo(r));
    EXPECT_EQ(r.notes.back().san, "e5");
    EXPECT_FALSE(h.redo(r));
}

TEST(Commands, IllegalMoveIsNotRecorded) {
    GameRecord r{Game(), {}, {}};
    CommandHistory h;
    EXPECT_FALSE(h.execute(std::make_unique<MoveCommand>(Move{0, 63}), r));
    EXPECT_FALSE(h.can_undo());
    EXPECT_TRUE(r.notes.empty());
}

TEST(Commands, NewMoveForgetsRedo) {
    GameRecord r{Game(), {}, {}};
    CommandHistory h;
    h.execute(std::make_unique<MoveCommand>(uci(r.game, "e2e4")), r);
    h.undo(r);
    h.execute(std::make_unique<MoveCommand>(uci(r.game, "d2d4")), r);
    EXPECT_FALSE(h.can_redo());
    EXPECT_EQ(r.notes.back().san, "d4");
}

TEST(Commands, UndoRestoresTheClock) {
    ManualClock t;
    GameRecord r{Game(), {}, ChessClock({3min, 2s}, t)};
    r.clock.start(Color::White);
    CommandHistory h;
    t.advance(20s);
    h.execute(std::make_unique<MoveCommand>(uci(r.game, "e2e4")), r);
    EXPECT_EQ(r.clock.remaining(Color::White), 3min - 20s + 2s);
    h.undo(r);
    EXPECT_EQ(r.clock.active(), Color::White);
    EXPECT_EQ(r.clock.remaining(Color::White), 3min - 20s);  // the time used is not refunded, the increment is
}

namespace {
class MapStore final : public SettingsStore {
public:
    std::optional<std::string> get(std::string_view key) const override {
        const auto it = values.find(std::string(key));
        return it == values.end() ? std::nullopt : std::optional(it->second);
    }
    void set(std::string_view key, const std::string& value) override { values[std::string(key)] = value; }
    std::map<std::string, std::string> values;
};
}  // namespace

TEST(Settings, RoundTrip) {
    MapStore store;
    AppSettings s;
    s.level = 7;
    s.color = 1;
    s.coach = false;
    s.time_control = 3;
    s.theme = "Green";
    s.engine_path = "C:/engines/stockfish.exe";
    s.save(store);
    const AppSettings back = AppSettings::load(store);
    EXPECT_EQ(back.level, 7);
    EXPECT_EQ(back.color, 1);
    EXPECT_FALSE(back.coach);
    EXPECT_EQ(back.time_control, 3);
    EXPECT_EQ(back.theme, "Green");
    EXPECT_EQ(back.engine_path, "C:/engines/stockfish.exe");
}

TEST(Settings, BadValuesFallBackToDefaults) {
    MapStore store;
    store.values = {{"play/level", "99"}, {"play/color", "x"}, {"view/theme", "Purple"}, {"play/time_control", "-1"}};
    const AppSettings s = AppSettings::load(store);
    EXPECT_EQ(s.level, AppSettings{}.level);
    EXPECT_EQ(s.color, 0);
    EXPECT_EQ(s.theme, "Brown");
    EXPECT_EQ(s.time_control, 0);
    EXPECT_FALSE(time_control_options()[0].tc.enabled());
}

TEST(Settings, OpponentAndOnlineRoundTripButNeverThePassword) {
    MapStore store;
    AppSettings s;
    s.opponent = "own";
    s.own_threads = 4;
    s.own_nnue = false;
    s.online_host = "chess.example.com";
    s.online_port = "7879";
    s.online_tls = true;
    s.online_ca = "C:/certs/ca.pem";
    s.online_user = "alice";
    s.save(store);
    const AppSettings back = AppSettings::load(store);
    EXPECT_EQ(back.opponent, "own");
    EXPECT_EQ(back.own_threads, 4);
    EXPECT_FALSE(back.own_nnue);
    EXPECT_EQ(back.online_host, "chess.example.com");
    EXPECT_EQ(back.online_port, "7879");
    EXPECT_TRUE(back.online_tls);
    EXPECT_EQ(back.online_ca, "C:/certs/ca.pem");
    EXPECT_EQ(back.online_user, "alice");
    for (const auto& [key, value] : store.values) EXPECT_EQ(key.find("password"), std::string::npos) << key;

    store.values = {{"play/opponent", "deep blue"}, {"engine/own_threads", "1000"}};
    const AppSettings bad = AppSettings::load(store);
    EXPECT_EQ(bad.opponent, "stockfish");
    EXPECT_EQ(bad.own_threads, 1);
}

/**
 * @file new_game_tests.cpp
 * @brief The New game screen's logic: choosing the engine, time controls, the
 *        options kept in the settings, and plan_game.
 */

#include <gtest/gtest.h>

#include <map>
#include <random>
#include <set>

#include "app/new_game.hpp"

using namespace chess;
using namespace std::chrono_literals;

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

// --- choosing the engine -------------------------------------------------------

TEST(ChooseEngine, KeepsStockfishWhenItIsInstalled) {
    const EngineChoice c = choose_engine(EngineKind::Stockfish, true);
    EXPECT_EQ(c.engine, EngineKind::Stockfish);
    EXPECT_TRUE(c.note.empty());
}

TEST(ChooseEngine, FallsBackToOurEngineAndSaysWhy) {
    const EngineChoice missing = choose_engine(EngineKind::Stockfish, false);
    EXPECT_EQ(missing.engine, EngineKind::Own);
    EXPECT_NE(missing.note.find("not found"), std::string::npos);
}

TEST(ChooseEngine, OurEngineIsNeverSwitched) {
    for (const bool stockfish : {true, false}) {
        const EngineChoice c = choose_engine(EngineKind::Own, stockfish);
        EXPECT_EQ(c.engine, EngineKind::Own);
        EXPECT_TRUE(c.note.empty());
    }
}

// --- time controls -----------------------------------------------------------------

TEST(TimeControl, ParsesAndFormats) {
    const auto tc = parse_time_control("3+2");
    ASSERT_TRUE(tc);
    EXPECT_EQ(tc->base, 3min);
    EXPECT_EQ(tc->increment, 2s);
    EXPECT_EQ(format_time_control(*tc), "3+2");
    EXPECT_EQ(format_time_control(*parse_time_control("0.5+0")), "0.5+0");
    EXPECT_FALSE(parse_time_control("fast"));
    EXPECT_FALSE(parse_time_control("0+5"));
    EXPECT_EQ(classify(*parse_time_control("1+0")), Speed::Bullet);
    EXPECT_EQ(classify(*parse_time_control("3+2")), Speed::Blitz);
    EXPECT_EQ(classify(*parse_time_control("15+10")), Speed::Rapid);
    EXPECT_EQ(classify(*parse_time_control("30+0")), Speed::Classical);
}

// --- the New game options -------------------------------------------------------

TEST(NewGameOptions, RoundTripThroughTheSettings) {
    MapStore store;
    NewGameOptions o;
    o.side = Side::Random;
    o.time = TimeControl{3min, 2s};
    o.engine = EngineKind::Own;
    o.level = 9;
    o.save(store);
    const NewGameOptions back = NewGameOptions::load(store);
    EXPECT_EQ(back.side, Side::Random);
    ASSERT_TRUE(back.time);
    EXPECT_EQ(back.time->base, 3min);
    EXPECT_EQ(back.time->increment, 2s);
    EXPECT_EQ(back.engine, EngineKind::Own);
    EXPECT_EQ(back.level, 9);
}

TEST(NewGameOptions, UntimedRoundTrips) {
    MapStore store;
    NewGameOptions().save(store);
    EXPECT_FALSE(NewGameOptions::load(store).time);
}

TEST(NewGameOptions, BrokenValuesFallBackToDefaults) {
    MapStore store;
    store.values = {{"newgame/level", "99"}, {"newgame/time", "fast"}, {"newgame/side", "?"}};
    const NewGameOptions o = NewGameOptions::load(store);
    const NewGameOptions d;
    EXPECT_EQ(o.level, d.level);
    EXPECT_FALSE(o.time);
    EXPECT_EQ(o.side, Side::White);
}

// --- plan_game ---------------------------------------------------------------------

TEST(PlanGame, PlayingBlackTheEngineMovesFirst) {
    std::mt19937 rng(1);
    NewGameOptions o;
    o.side = Side::Black;
    o.time = TimeControl{5min, 0s};
    const GameSetup s = plan_game(o, false, rng);
    EXPECT_EQ(s.me, Color::Black);
    EXPECT_EQ(s.engine, EngineKind::Own);
    EXPECT_FALSE(s.engine_note.empty());  // Stockfish was not found
    EXPECT_NE(s.description.find("Blitz 5+0"), std::string::npos) << s.description;
    EXPECT_NE(s.description.find("you play Black"), std::string::npos) << s.description;
}

TEST(PlanGame, RandomSideGivesBothColours) {
    std::mt19937 rng(3);
    NewGameOptions o;
    o.side = Side::Random;
    std::set<Color> sides;
    for (int i = 0; i < 20; ++i) {
        const GameSetup s = plan_game(o, true, rng);
        sides.insert(s.me);
        EXPECT_NE(s.description.find("you got"), std::string::npos);
    }
    EXPECT_EQ(sides.size(), 2u);
}

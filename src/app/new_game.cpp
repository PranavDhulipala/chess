/**
 * @file new_game.cpp
 * @brief The New game screen's logic: time controls, engine choice, stored
 *        options and plan_game().
 */
#include "app/new_game.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <format>

#include "app/levels.hpp"

namespace chess {

using namespace std::chrono_literals;

std::string_view to_string(Speed s) {
    switch (s) {
        case Speed::Bullet: return "Bullet";
        case Speed::Blitz: return "Blitz";
        case Speed::Rapid: return "Rapid";
        case Speed::Classical: return "Classical";
    }
    return "Classical";
}

Speed classify(const TimeControl& tc) {
    const auto estimate = tc.base + 40 * tc.increment;
    if (estimate < 3min) return Speed::Bullet;
    if (estimate < 8min) return Speed::Blitz;
    if (estimate < 25min) return Speed::Rapid;
    return Speed::Classical;
}

std::span<const TimeControlPreset> time_control_presets() {
    static constexpr std::array<TimeControlPreset, 8> presets{{
        {"1+0", {1min, 0s}},
        {"2+1", {2min, 1s}},
        {"3+0", {3min, 0s}},
        {"3+2", {3min, 2s}},
        {"5+0", {5min, 0s}},
        {"10+0", {10min, 0s}},
        {"15+10", {15min, 10s}},
        {"30+0", {30min, 0s}},
    }};
    return presets;
}

std::optional<TimeControl> parse_time_control(std::string_view text) {
    const auto plus = text.find('+');
    if (plus == std::string_view::npos) return std::nullopt;
    const std::string_view minutes = text.substr(0, plus), seconds = text.substr(plus + 1);
    double m = 0;
    int s = 0;
    const auto [mend, mec] = std::from_chars(minutes.data(), minutes.data() + minutes.size(), m);
    const auto [send, sec] = std::from_chars(seconds.data(), seconds.data() + seconds.size(), s);
    if (mec != std::errc{} || mend != minutes.data() + minutes.size() || sec != std::errc{} || send != seconds.data() + seconds.size())
        return std::nullopt;
    if (m <= 0 || m > 24 * 60 || s < 0 || s > 600) return std::nullopt;
    return TimeControl{Millis(std::llround(m * 60'000)), Millis(s * 1000LL)};
}

std::string format_time_control(const TimeControl& tc) {
    if (!tc.enabled()) return "-";
    const auto ms = tc.base.count();
    const std::string base = ms % 60'000 == 0 ? std::to_string(ms / 60'000) : std::format("{:g}", static_cast<double>(ms) / 60'000);
    return std::format("{}+{}", base, std::chrono::duration_cast<std::chrono::seconds>(tc.increment).count());
}

std::string_view engine_name(EngineKind e) { return e == EngineKind::Stockfish ? "Stockfish" : "Chess engine"; }

EngineChoice choose_engine(EngineKind preferred, bool stockfish_available) {
    if (preferred == EngineKind::Own) return {EngineKind::Own, {}};
    if (!stockfish_available) return {EngineKind::Own, "Stockfish was not found: the Chess engine plays instead."};
    return {EngineKind::Stockfish, {}};
}

NewGameOptions NewGameOptions::load(const SettingsStore& store) {
    NewGameOptions o;
    const std::string side = store.get("newgame/side").value_or("white");
    o.side = side == "black" ? Side::Black : side == "random" ? Side::Random : Side::White;
    if (const auto t = store.get("newgame/time")) o.time = parse_time_control(*t);
    o.engine = store.get("newgame/engine") == std::optional<std::string>("own") ? EngineKind::Own : EngineKind::Stockfish;
    const std::string level = store.get("newgame/level").value_or("");
    int l = 0;
    std::from_chars(level.data(), level.data() + level.size(), l);
    if (l >= 1 && l <= static_cast<int>(levels().size())) o.level = l;
    return o;
}

void NewGameOptions::save(SettingsStore& store) const {
    store.set("newgame/side", side == Side::Black ? "black" : side == Side::Random ? "random" : "white");
    store.set("newgame/time", time ? format_time_control(*time) : "-");
    store.set("newgame/engine", engine == EngineKind::Own ? "own" : "stockfish");
    store.set("newgame/level", std::to_string(level));
}

GameSetup plan_game(const NewGameOptions& o, bool stockfish_available, std::mt19937& rng) {
    GameSetup setup;
    switch (o.side) {
        case Side::White: setup.me = Color::White; break;
        case Side::Black: setup.me = Color::Black; break;
        case Side::Random: setup.me = std::bernoulli_distribution(0.5)(rng) ? Color::White : Color::Black; break;
    }
    const EngineChoice choice = choose_engine(o.engine, stockfish_available);
    setup.engine = choice.engine;
    setup.engine_note = choice.note;

    // "Blitz 3+2, vs computer (level 5), you play White"
    if (o.time && o.time->enabled())
        setup.description = std::format("{} {}, vs computer", to_string(classify(*o.time)), format_time_control(*o.time));
    else
        setup.description = "Vs computer";
    setup.description += std::format(" (level {})", o.level);
    if (o.side == Side::Random) setup.description += setup.me == Color::White ? ", you got White" : ", you got Black";
    else setup.description += setup.me == Color::White ? ", you play White" : ", you play Black";
    return setup;
}

}  // namespace chess

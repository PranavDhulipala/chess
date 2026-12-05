#include "app/game_mode.hpp"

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
        case Speed::Correspondence: return "Correspondence";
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
    if (mec != std::errc{} || mend != minutes.data() + minutes.size() || sec != std::errc{} ||
        send != seconds.data() + seconds.size())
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

std::string_view to_string(ModeKind k) {
    switch (k) {
        case ModeKind::VsComputer: return "Vs computer";
        case ModeKind::Variant: return "Variant";
        case ModeKind::Handicap: return "Handicap";
        case ModeKind::Practice: return "Practice";
        case ModeKind::Puzzles: return "Puzzles";
        case ModeKind::PuzzleRun: return "Puzzle run";
        case ModeKind::Analysis: return "Analysis board";
        case ModeKind::Online: return "Online";
        case ModeKind::Correspondence: return "Correspondence";
    }
    return "Vs computer";
}

GameMode GameMode::vs_computer(int level, Side side, std::optional<TimeControl> tc) {
    GameMode m;
    m.kind = ModeKind::VsComputer;
    m.level = level;
    m.side = side;
    m.time = tc;
    return m;
}

GameMode GameMode::variant_game(Variant v, int level, Side side, std::optional<TimeControl> tc) {
    GameMode m = vs_computer(level, side, tc);
    m.kind = ModeKind::Variant;
    m.variant = v;
    return m;
}

GameMode GameMode::handicap_game(Handicap h, int level, Side side) {
    GameMode m = vs_computer(level, side);
    m.kind = ModeKind::Handicap;
    m.handicap = h;
    return m;
}

GameMode GameMode::practice(std::string scenario_id) {
    GameMode m;
    m.kind = ModeKind::Practice;
    m.scenario_id = std::move(scenario_id);
    return m;
}

GameMode GameMode::puzzles() {
    GameMode m;
    m.kind = ModeKind::Puzzles;
    return m;
}

GameMode GameMode::puzzle_run(std::chrono::minutes minutes, int strikes) {
    GameMode m;
    m.kind = ModeKind::PuzzleRun;
    m.puzzle_minutes = minutes;
    m.strikes = strikes;
    return m;
}

GameMode GameMode::analysis(Variant v) {
    GameMode m;
    m.kind = ModeKind::Analysis;
    m.variant = v;
    return m;
}

GameMode GameMode::online(TimeControl tc, bool rated) {
    GameMode m;
    m.kind = ModeKind::Online;
    m.time = tc;
    m.rated = rated;
    m.side = Side::Random;
    return m;
}

GameMode GameMode::correspondence(int days_per_move) {
    GameMode m;
    m.kind = ModeKind::Correspondence;
    m.correspondence_days = days_per_move;
    m.side = Side::Random;
    return m;
}

std::expected<void, std::string> GameMode::validate() const {
    const auto fail = [](std::string why) { return std::unexpected(std::move(why)); };
    if (needs_engine() && (level < 1 || level > static_cast<int>(levels().size())))
        return fail(std::format("level must be 1 to {}", levels().size()));
    if (kind == ModeKind::Variant && variant == Variant::Standard) return fail("pick a variant");
    if (kind != ModeKind::Variant && kind != ModeKind::Analysis && variant != Variant::Standard)
        return fail(std::string(to_string(kind)) + " games are standard chess");
    if (kind == ModeKind::Handicap && handicap == Handicap::None) return fail("pick a handicap");
    if (kind != ModeKind::Handicap && handicap != Handicap::None) return fail("handicaps are for handicap games");
    if (kind == ModeKind::Practice && scenario_id.empty()) return fail("pick a scenario");
    if (kind == ModeKind::PuzzleRun && (puzzle_minutes <= std::chrono::minutes::zero() || strikes < 1))
        return fail("a puzzle run needs time and at least one strike");
    const bool clockless = kind == ModeKind::Puzzles || kind == ModeKind::PuzzleRun || kind == ModeKind::Analysis ||
                           kind == ModeKind::Practice || kind == ModeKind::Correspondence;
    if (clockless && time) return fail(std::string(to_string(kind)) + " has no game clock");
    if (kind == ModeKind::Online && !uses_clock()) return fail("online games need a time control");
    if (kind == ModeKind::Correspondence && (correspondence_days < 1 || correspondence_days > 14))
        return fail("correspondence: 1 to 14 days per move");
    return {};
}

bool GameMode::needs_engine() const {
    return kind == ModeKind::VsComputer || kind == ModeKind::Variant || kind == ModeKind::Handicap ||
           kind == ModeKind::Practice;
}

std::optional<Speed> GameMode::speed() const {
    if (kind == ModeKind::Correspondence) return Speed::Correspondence;
    if (!uses_clock()) return std::nullopt;
    return classify(*time);
}

Color GameMode::resolve_side(std::mt19937& rng) const {
    switch (side) {
        case Side::White: return Color::White;
        case Side::Black: return Color::Black;
        case Side::Random: return std::bernoulli_distribution(0.5)(rng) ? Color::White : Color::Black;
    }
    return Color::White;
}

std::expected<Position, std::string> GameMode::start_position(std::mt19937& rng) const {
    if (kind == ModeKind::Handicap) return HandicapBuilder(handicap_giver).preset(handicap).build();
    if (variant == Variant::Chess960) return Position::chess960_start(std::uniform_int_distribution<int>(0, 959)(rng));
    return Position::start(variant);
}

ChessClock GameMode::make_clock(const ClockSource& source) const {
    return uses_clock() ? ChessClock(*time, source) : ChessClock();
}

std::string GameMode::describe() const {
    std::string out;
    if (const auto s = speed()) {
        out += to_string(*s);
        if (uses_clock()) out += " " + format_time_control(*time);
        out += ", ";
    }
    switch (kind) {
        case ModeKind::Variant: out += std::format("{} vs computer", variant_name(variant)); break;
        case ModeKind::Handicap: out += std::format("{} vs computer", handicap_name(handicap)); break;
        case ModeKind::Practice: out += "Practice: " + scenario_id; break;
        case ModeKind::PuzzleRun:
            out += std::format("Puzzle run, {} min, {} strikes", puzzle_minutes.count(), strikes);
            break;
        case ModeKind::Analysis:
            out += variant == Variant::Standard ? "Analysis board" : std::format("Analysis board ({})", variant_name(variant));
            break;
        case ModeKind::Correspondence: out += std::format("{} days per move", correspondence_days); break;
        default: out += to_string(kind); break;
    }
    if (needs_engine() && kind != ModeKind::Practice) out += std::format(" (level {})", level);
    if (kind == ModeKind::Online) out += rated ? ", rated" : ", casual";
    if (needs_engine() && kind != ModeKind::Practice)
        out += side == Side::Random ? ", random side" : side == Side::White ? ", you play White" : ", you play Black";
    return out;
}

}  // namespace chess

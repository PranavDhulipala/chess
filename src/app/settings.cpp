#include "app/settings.hpp"

#include <algorithm>
#include <array>
#include <charconv>

#include "app/levels.hpp"

namespace chess {

namespace {

using namespace std::chrono_literals;

constexpr std::array<TimeControlOption, 6> kTimeControls{{
    {"No clock", {}},
    {"1+0 bullet", {1min, 0s}},
    {"3+2 blitz", {3min, 2s}},
    {"5+3 blitz", {5min, 3s}},
    {"10+5 rapid", {10min, 5s}},
    {"15+10 rapid", {15min, 10s}},
}};

constexpr std::array<std::string_view, 3> kThemes{"Brown", "Blue", "Green"};

std::optional<int> to_int(const std::optional<std::string>& s) {
    if (!s) return std::nullopt;
    int v = 0;
    const auto [end, ec] = std::from_chars(s->data(), s->data() + s->size(), v);
    if (ec != std::errc{} || end != s->data() + s->size()) return std::nullopt;
    return v;
}

int int_in_range(const SettingsStore& store, std::string_view key, int fallback, int lo, int hi) {
    const auto v = to_int(store.get(key));
    return v && *v >= lo && *v <= hi ? *v : fallback;
}

}  // namespace

std::span<const TimeControlOption> time_control_options() { return kTimeControls; }
std::span<const std::string_view> board_themes() { return kThemes; }

AppSettings AppSettings::load(const SettingsStore& store) {
    AppSettings s;
    s.level = int_in_range(store, "play/level", s.level, 0, static_cast<int>(levels().size()) - 1);
    s.color = int_in_range(store, "play/color", s.color, 0, 2);
    s.time_control = int_in_range(store, "play/time_control", s.time_control, 0, static_cast<int>(kTimeControls.size()) - 1);
    if (const auto coach = store.get("play/coach")) s.coach = *coach != "false" && *coach != "0";
    if (const auto theme = store.get("view/theme"); theme && std::ranges::find(kThemes, *theme) != kThemes.end()) s.theme = *theme;
    s.engine_path = store.get("engine/path").value_or("");
    return s;
}

void AppSettings::save(SettingsStore& store) const {
    store.set("play/level", std::to_string(level));
    store.set("play/color", std::to_string(color));
    store.set("play/time_control", std::to_string(time_control));
    store.set("play/coach", coach ? "true" : "false");
    store.set("view/theme", theme);
    store.set("engine/path", engine_path);
}

}  // namespace chess

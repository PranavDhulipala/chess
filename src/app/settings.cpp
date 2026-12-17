/**
 * @file settings.cpp
 * @brief Loading and saving AppSettings, with validation of what is read.
 */
#include "app/settings.hpp"

#include <algorithm>
#include <array>
#include <charconv>

namespace chess {

namespace {

constexpr std::array<std::string_view, 3> kThemes{"Brown", "Blue", "Green"};

}  // namespace

std::span<const std::string_view> board_themes() { return kThemes; }

AppSettings AppSettings::load(const SettingsStore& store) {
    AppSettings s;
    if (const auto coach = store.get("play/coach")) s.coach = *coach != "false" && *coach != "0";
    if (const auto theme = store.get("view/theme"); theme && std::ranges::find(kThemes, *theme) != kThemes.end()) s.theme = *theme;
    s.engine_path = store.get("engine/path").value_or("");
    const std::string threads = store.get("engine/own_threads").value_or("");
    int n = 0;
    std::from_chars(threads.data(), threads.data() + threads.size(), n);
    if (n >= 1 && n <= 64) s.own_threads = n;
    if (const auto nnue = store.get("engine/own_nnue")) s.own_nnue = *nnue != "false" && *nnue != "0";
    return s;
}

void AppSettings::save(SettingsStore& store) const {
    store.set("play/coach", coach ? "true" : "false");
    store.set("view/theme", theme);
    store.set("engine/path", engine_path);
    store.set("engine/own_threads", std::to_string(own_threads));
    store.set("engine/own_nnue", own_nnue ? "true" : "false");
}

}  // namespace chess

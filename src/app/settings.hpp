#pragma once
// The user's preferences, without Qt. The app stores them with QSettings
// (src/ui/qt_settings_store.hpp), tests with a std::map. load() never
// trusts what it reads: values from an older version, or edited by hand,
// are clamped or replaced by defaults.

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "app/clock.hpp"

namespace chess {

class SettingsStore {
public:
    virtual ~SettingsStore() = default;
    virtual std::optional<std::string> get(std::string_view key) const = 0;
    virtual void set(std::string_view key, const std::string& value) = 0;
};

struct TimeControlOption {
    std::string_view name;  // "5+3"
    TimeControl tc;
};
std::span<const TimeControlOption> time_control_options();  // [0] is "No clock"
std::span<const std::string_view> board_themes();          // "Brown", "Blue", "Green"

struct AppSettings {
    int level = 3;                 // index into levels()
    int color = 0;                 // 0 White, 1 Black, 2 Random
    bool coach = true;
    int time_control = 0;          // index into time_control_options()
    std::string theme = "Brown";   // one of board_themes()
    std::string engine_path;       // empty: search for Stockfish
    // The opponent (tracks 8 and 9). Online play is chosen per session, not stored.
    std::string opponent = "stockfish";  // "stockfish" or "own"
    int own_threads = 1;                 // our engine: 1..64 search threads (Lazy SMP)
    bool own_nnue = false;               // our engine: NNUE evaluation (else PeSTO; NNUE is weaker for now)
    // The last online server and user (never the password).
    std::string online_host = "127.0.0.1";
    std::string online_port = "7878";
    bool online_tls = false;
    std::string online_ca;
    std::string online_user;

    static AppSettings load(const SettingsStore& store);
    void save(SettingsStore& store) const;
};

}  // namespace chess

/**
 * @file settings.hpp
 * @brief The user's preferences, without Qt.
 *
 * The app stores them with QSettings (include/ui/qt_settings_store.hpp),
 * tests with a std::map. load() never trusts what it reads: values from an
 * older version, or edited by hand, are clamped or replaced by defaults.
 */
#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>


namespace chess {

/** @brief A key-value store for settings; keys look like "view/theme". */
class SettingsStore {
public:
    virtual ~SettingsStore() = default;
    /**
     * @brief Reads a value.
     * @param key The key.
     * @return The value, or nullopt if the key isn't set.
     */
    virtual std::optional<std::string> get(std::string_view key) const = 0;
    /**
     * @brief Writes a value.
     * @param key The key.
     * @param value The value.
     */
    virtual void set(std::string_view key, const std::string& value) = 0;
};

/** @brief The board colour themes: "Brown", "Blue", "Green". */
std::span<const std::string_view> board_themes();

/** @brief The app-wide preferences. */
struct AppSettings {
    bool coach = true;             // grade my moves
    std::string theme = "Brown";   // one of board_themes()
    std::string engine_path;       // empty: search for Stockfish
    int own_threads = 1;                 // our engine: 1..64 search threads (Lazy SMP)
    bool own_nnue = false;               // our engine: NNUE evaluation (else PeSTO; NNUE is weaker for now)

    /**
     * @brief Reads the preferences. Missing or invalid values keep their defaults.
     * @param store The settings.
     * @return The preferences.
     */
    static AppSettings load(const SettingsStore& store);
    /**
     * @brief Writes the preferences.
     * @param store The settings.
     */
    void save(SettingsStore& store) const;
};

}  // namespace chess

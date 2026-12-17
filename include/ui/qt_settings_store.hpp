/**
 * @file qt_settings_store.hpp
 * @brief chess::SettingsStore on top of QSettings (the registry on Windows,
 *        ~/.config on Linux).
 */
#pragma once

#include <QSettings>

#include "app/settings.hpp"

/** @brief Keeps the app's settings as strings under the "Chess" organisation and application. */
class QtSettingsStore final : public chess::SettingsStore {
public:
    /** @brief Opens the app's settings. */
    QtSettingsStore() : settings_("Chess", "Chess") {}

    /**
     * @brief Reads a value.
     * @param key The key, such as "engine/path".
     * @return The value as text, or nullopt if the key was never set.
     */
    std::optional<std::string> get(std::string_view key) const override {
        const QString k = QString::fromUtf8(key.data(), static_cast<qsizetype>(key.size()));
        if (!settings_.contains(k)) return std::nullopt;
        return settings_.value(k).toString().toStdString();
    }
    /** @brief Stores `value` under `key`; QSettings writes it to disk later. */
    void set(std::string_view key, const std::string& value) override {
        settings_.setValue(QString::fromUtf8(key.data(), static_cast<qsizetype>(key.size())), QString::fromStdString(value));
    }
    /** @brief The underlying QSettings, for values that aren't app settings (window geometry). */
    QSettings& qsettings() { return settings_; }

private:
    mutable QSettings settings_;
};

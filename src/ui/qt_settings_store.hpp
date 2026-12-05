#pragma once
// SettingsStore on top of QSettings (registry on Windows, ~/.config on Linux).

#include <QSettings>

#include "app/settings.hpp"

class QtSettingsStore final : public chess::SettingsStore {
public:
    QtSettingsStore() : settings_("ChessCpp", "ChessCpp") {}

    std::optional<std::string> get(std::string_view key) const override {
        const QString k = QString::fromUtf8(key.data(), static_cast<qsizetype>(key.size()));
        if (!settings_.contains(k)) return std::nullopt;
        return settings_.value(k).toString().toStdString();
    }
    void set(std::string_view key, const std::string& value) override {
        settings_.setValue(QString::fromUtf8(key.data(), static_cast<qsizetype>(key.size())), QString::fromStdString(value));
    }
    QSettings& qsettings() { return settings_; }

private:
    mutable QSettings settings_;
};

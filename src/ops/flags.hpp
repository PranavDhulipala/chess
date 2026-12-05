#pragma once
// Feature flags: named switches read *while the program runs*, so behaviour
// can change without a deploy (and change back without a rollback).
//
//   if (flags.enabled("protocol.v2")) ...           // a rollout switch
//   const auto ms = flags.number("fault.db_latency_ms");  // an incident drill
//
// Values are strings ("true", "250"); typed getters parse them, with a
// default for a missing or malformed value (a bad flag must never crash the
// server). Every read takes a short shared lock on an immutable snapshot;
// updates swap the snapshot, so readers never see half an update.
//
// Sources: the configuration (config.hpp) at startup, then a flags file that
// FlagsWatcher re-reads when it changes (an operator edits it, or a config
// system writes it). GET /api/flags shows the current values.
//
// The flags chess_server knows: see docs/ops/flags.md.

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <thread>

namespace chess::ops {

class FeatureFlags {
public:
    using Map = std::map<std::string, std::string, std::less<>>;

    FeatureFlags() = default;
    explicit FeatureFlags(Map initial);

    bool enabled(std::string_view name, bool fallback = false) const;
    std::int64_t number(std::string_view name, std::int64_t fallback = 0) const;
    std::string text(std::string_view name, std::string_view fallback = {}) const;

    void set(std::string name, std::string value);
    // Replaces every flag that came from the file with `values`; `base`
    // (from the configuration) stays underneath.
    void replace(Map values);

    Map snapshot() const;
    std::uint64_t generation() const;  // +1 per change: cheap "did anything change?"
    std::string to_json() const;

    // Reads a JSON object of flags {"name": value, ...}. Values may be
    // strings, numbers or booleans.
    static std::expected<Map, std::string> parse_json(std::string_view text);

private:
    void publish(Map next);  // caller holds the unique lock

    Map base_;     // from the configuration
    Map overlay_;  // from the flags file (wins)
    mutable std::shared_mutex mutex_;
    std::shared_ptr<const Map> current_ = std::make_shared<const Map>();
    std::uint64_t generation_ = 0;
};

// Polls a flags file and applies it when its content changes. Polling (not inotify) keeps it portable and simple; a second of
// delay is fine for a flag.
class FlagsWatcher {
public:
    FlagsWatcher(FeatureFlags& flags, std::filesystem::path file, std::chrono::milliseconds interval,
                 std::function<void(std::string_view)> on_event = {});
    ~FlagsWatcher();
    FlagsWatcher(const FlagsWatcher&) = delete;
    FlagsWatcher& operator=(const FlagsWatcher&) = delete;

    // Reads the file now if it changed. Returns true if the flags were updated.
    std::expected<bool, std::string> poll();

private:
    FeatureFlags& flags_;
    std::filesystem::path file_;
    std::function<void(std::string_view)> on_event_;
    std::string last_content_;
    bool loaded_once_ = false;
    std::jthread thread_;
};

}  // namespace chess::ops

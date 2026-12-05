#pragma once
// Loads evaluation/annotation plugins (shared objects implementing
// plugin_abi.h) at runtime with dlopen/dlsym, and wraps them in C++.

#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "daemon/plugin_abi.h"

namespace chess::daemon {

class Plugin {
public:
    std::string_view name() const { return api_->name ? api_->name : "?"; }
    std::string_view description() const { return api_->description ? api_->description : ""; }
    const std::filesystem::path& path() const { return path_; }

    // Centipawns from White's view, or nullopt if the plugin has no opinion.
    std::optional<int> evaluate(const std::string& fen) const;
    // Empty if the plugin has no annotate function or no comment.
    std::string annotate(const std::string& fen_before, const std::string& move, const std::string& fen_after) const;

private:
    friend class PluginHost;
    struct Closer {
        void operator()(void* handle) const;  // dlclose
    };
    // Member order matters: `handle_` is destroyed last, after nothing can
    // use `api_` (which points into the plugin's memory) any more.
    std::unique_ptr<void, Closer> handle_;
    const chess_plugin_v1* api_ = nullptr;
    std::filesystem::path path_;
};

class PluginHost {
public:
    // Loads one plugin; on failure, nothing is kept loaded.
    std::expected<void, std::string> load(const std::filesystem::path& path);
    // Loads every *.so in `dir` (sorted by name); returns one message per failure.
    std::vector<std::string> load_directory(const std::filesystem::path& dir);

    const std::vector<Plugin>& plugins() const { return plugins_; }

private:
    std::vector<Plugin> plugins_;
};

}  // namespace chess::daemon

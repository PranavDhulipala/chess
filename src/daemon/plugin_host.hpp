#pragma once
// Loads evaluation/annotation plugins (shared objects implementing
// plugin_abi.h) at runtime with dlopen/dlsym, and wraps them in C++.
//
// Track 12: both classes use the pimpl idiom. All their data lives in an
// `Impl` defined in plugin_host.cpp, so this header shows no data members, no
// <dlfcn.h> and not even the C struct from plugin_abi.h. Code that includes
// it does not need recompiling when the plugin ABI grows a field (1.0 -> 1.1
// did) or the host changes how it stores plugins. The price: one heap
// allocation per object and one indirection per call, which is nothing next
// to a call into a dlopen'ed library. See docs/api/ADR-0002-pimpl-for-library-classes.md.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace chess::daemon {

// The plugin ABI version a plugin was built for: 1.0 plugins have no minor
// field, so they report {1, 0}.
struct PluginAbiVersion {
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    bool operator==(const PluginAbiVersion&) const = default;
};

class Plugin {
public:
    // Movable, not copyable (it owns the dlopen handle). The special members
    // are defined in the .cpp, where Impl is complete: with an incomplete
    // Impl, the compiler could not generate unique_ptr<Impl>'s destructor here.
    Plugin(Plugin&&) noexcept;
    Plugin& operator=(Plugin&&) noexcept;
    ~Plugin();

    std::string_view name() const;
    std::string_view description() const;
    const std::filesystem::path& path() const;
    PluginAbiVersion abi() const;
    // The plugin's own version string (ABI 1.1), empty if it doesn't say.
    std::string_view version() const;

    // Centipawns from White's view, or nullopt if the plugin has no opinion.
    std::optional<int> evaluate(const std::string& fen) const;
    // Empty if the plugin has no annotate function or no comment.
    std::string annotate(const std::string& fen_before, const std::string& move, const std::string& fen_after) const;
    // ABI 1.1: one line explaining evaluate(fen). Empty for 1.0 plugins and
    // plugins without an explain function.
    std::string explain(const std::string& fen) const;

private:
    friend class PluginHost;
    struct Impl;
    explicit Plugin(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

class PluginHost {
public:
    PluginHost();
    PluginHost(PluginHost&&) noexcept;
    PluginHost& operator=(PluginHost&&) noexcept;
    ~PluginHost();

    // Loads one plugin; on failure, nothing is kept loaded.
    std::expected<void, std::string> load(const std::filesystem::path& path);
    // Loads every *.so in `dir` (sorted by name); returns one message per failure.
    std::vector<std::string> load_directory(const std::filesystem::path& dir);

    // A view, not a `const std::vector<Plugin>&`: how the host stores its
    // plugins is its own business (the container is an implementation detail).
    std::span<const Plugin> plugins() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess::daemon

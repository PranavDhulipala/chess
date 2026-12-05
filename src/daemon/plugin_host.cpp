#include "daemon/plugin_host.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <utility>

#include <dlfcn.h>

#include "daemon/plugin_abi.h"

namespace chess::daemon {

namespace {

struct DlClose {
    void operator()(void* handle) const {
        if (handle) dlclose(handle);
    }
};

// The fields added in ABI 1.1, copied out of the plugin's struct at load time.
struct Extensions {
    std::uint32_t abi_minor = 0;  // 0 for a 1.0 plugin
    const char* version = nullptr;
    size_t (*explain)(const char*, char*, size_t) = nullptr;
};

// Reads the ABI 1.1 fields, but only those the plugin's struct really has: a
// 1.0 plugin's struct ends right after `annotate`, and reading past it reads
// someone else's memory (the tests put a guard page there).
Extensions read_extensions(const chess_plugin_v1* api) {
    // BEGIN SOLUTION(track12): Read abi_minor, version and explain, each only if CHESS_PLUGIN_HAS_FIELD says the plugin's struct contains it.
    Extensions ext;
    if (CHESS_PLUGIN_HAS_FIELD(api, abi_minor)) ext.abi_minor = api->abi_minor;
    if (CHESS_PLUGIN_HAS_FIELD(api, version)) ext.version = api->version;
    if (CHESS_PLUGIN_HAS_FIELD(api, explain)) ext.explain = api->explain;
    return ext;
    // STUB (void)api;
    // STUB return {};
    // END SOLUTION
}

}  // namespace

// Everything a Plugin holds. Only this file knows the layout, so it can change
// (it did, for ABI 1.1) without recompiling the users of plugin_host.hpp.
struct Plugin::Impl {
    // Member order matters: `handle` is declared first, so it is destroyed
    // last, after nothing can use `api` (which points into the plugin's memory).
    std::unique_ptr<void, DlClose> handle;
    const chess_plugin_v1* api = nullptr;
    std::filesystem::path path;

    Extensions ext;  // ABI 1.1 fields, read once by the constructor
};

struct PluginHost::Impl {
    std::vector<Plugin> plugins;
};

namespace {

// Calls a plugin function that writes a NUL-terminated string into a buffer.
template <typename F, typename... Args>
std::string call_into_buffer(F* fn, const Args&... args) {
    std::array<char, 256> buf{};
    const std::size_t n = fn(args.c_str()..., buf.data(), buf.size());
    return std::string(buf.data(), std::min(n, buf.size() - 1));
}

}  // namespace

Plugin::Plugin(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) { impl_->ext = read_extensions(impl_->api); }
Plugin::Plugin(Plugin&&) noexcept = default;
Plugin& Plugin::operator=(Plugin&&) noexcept = default;
Plugin::~Plugin() = default;

std::string_view Plugin::name() const { return impl_->api->name ? impl_->api->name : "?"; }
std::string_view Plugin::description() const { return impl_->api->description ? impl_->api->description : ""; }
const std::filesystem::path& Plugin::path() const { return impl_->path; }
PluginAbiVersion Plugin::abi() const { return {impl_->api->abi_major, impl_->ext.abi_minor}; }
std::string_view Plugin::version() const { return impl_->ext.version ? impl_->ext.version : ""; }

std::optional<int> Plugin::evaluate(const std::string& fen) const {
    if (!impl_->api->evaluate) return std::nullopt;
    const std::int32_t v = impl_->api->evaluate(fen.c_str());
    if (v == CHESS_PLUGIN_NO_SCORE) return std::nullopt;
    return v;
}

std::string Plugin::annotate(const std::string& fen_before, const std::string& move, const std::string& fen_after) const {
    // annotate is the last 1.0 field: only read it if the plugin's struct has it.
    const chess_plugin_v1* api = impl_->api;
    if (!CHESS_PLUGIN_HAS_FIELD(api, annotate) || !api->annotate) return {};
    return call_into_buffer(api->annotate, fen_before, move, fen_after);
}

std::string Plugin::explain(const std::string& fen) const {
    // BEGIN SOLUTION(track12): Call the optional 1.1 explain function (impl_->ext.explain, saved at load time), or return "" if there is none.
    if (!impl_->ext.explain) return {};
    return call_into_buffer(impl_->ext.explain, fen);
    // STUB (void)fen;
    // STUB return {};
    // END SOLUTION
}

PluginHost::PluginHost() : impl_(std::make_unique<Impl>()) {}
PluginHost::PluginHost(PluginHost&&) noexcept = default;
PluginHost& PluginHost::operator=(PluginHost&&) noexcept = default;
PluginHost::~PluginHost() = default;

std::span<const Plugin> PluginHost::plugins() const { return impl_->plugins; }

std::expected<void, std::string> PluginHost::load(const std::filesystem::path& path) {
    // BEGIN SOLUTION(track6): dlopen (RTLD_NOW | RTLD_LOCAL), find the versioned entry symbol with dlsym, call it, and check abi_major, struct_size, name and evaluate before keeping the plugin.
    auto plugin = std::make_unique<Plugin::Impl>();
    plugin->path = path;
    // RTLD_NOW: resolve every symbol now, so a plugin with a missing
    //           dependency fails here, not in the middle of a request.
    // RTLD_LOCAL: its symbols don't leak into other plugins' lookups.
    dlerror();  // clear any old error
    plugin->handle.reset(dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL));
    if (!plugin->handle) {
        const char* err = dlerror();
        return std::unexpected(err ? err : "dlopen failed: " + path.string());
    }
    void* sym = dlsym(plugin->handle.get(), CHESS_PLUGIN_ENTRY_SYMBOL);
    if (!sym) return std::unexpected(path.string() + ": no " CHESS_PLUGIN_ENTRY_SYMBOL " (not a ChessCpp plugin, or built for another ABI)");
    // POSIX guarantees that a data pointer from dlsym converts to a function pointer.
    const auto entry = reinterpret_cast<chess_plugin_entry_fn>(sym);
    const chess_plugin_v1* api = entry(CHESS_PLUGIN_ABI_MAJOR);
    if (!api) return std::unexpected(path.string() + ": plugin refused ABI version " + std::to_string(CHESS_PLUGIN_ABI_MAJOR));
    if (api->abi_major != CHESS_PLUGIN_ABI_MAJOR) {
        return std::unexpected(path.string() + ": plugin ABI " + std::to_string(api->abi_major) + ", host ABI " +
                               std::to_string(CHESS_PLUGIN_ABI_MAJOR));
    }
    // The fields every v1 plugin must have: up to and including evaluate.
    if (!CHESS_PLUGIN_HAS_FIELD(api, evaluate) || !api->name || !api->evaluate) {
        return std::unexpected(path.string() + ": incomplete plugin description");
    }
    const auto duplicate = std::ranges::find_if(impl_->plugins, [&](const Plugin& p) { return p.name() == api->name; });
    if (duplicate != impl_->plugins.end()) return std::unexpected(path.string() + ": a plugin named \"" + api->name + "\" is already loaded");
    plugin->api = api;
    impl_->plugins.push_back(Plugin(std::move(plugin)));  // reads the 1.1 fields
    return {};
    // STUB (void)path;
    // STUB return std::unexpected("TODO(track6): PluginHost::load");
    // END SOLUTION
}

std::vector<std::string> PluginHost::load_directory(const std::filesystem::path& dir) {
    std::vector<std::string> errors;
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".so") files.push_back(entry.path());
    }
    if (ec) {
        errors.push_back(dir.string() + ": " + ec.message());
        return errors;
    }
    std::ranges::sort(files);  // a stable, predictable order
    for (const auto& f : files) {
        if (auto ok = load(f); !ok) errors.push_back(ok.error());
    }
    return errors;
}

}  // namespace chess::daemon

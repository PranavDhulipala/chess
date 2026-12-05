#include "daemon/plugin_host.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>

#include <dlfcn.h>

namespace chess::daemon {

void Plugin::Closer::operator()(void* handle) const {
    if (handle) dlclose(handle);
}

std::optional<int> Plugin::evaluate(const std::string& fen) const {
    if (!api_->evaluate) return std::nullopt;
    const std::int32_t v = api_->evaluate(fen.c_str());
    if (v == CHESS_PLUGIN_NO_SCORE) return std::nullopt;
    return v;
}

std::string Plugin::annotate(const std::string& fen_before, const std::string& move, const std::string& fen_after) const {
    // annotate is the last v1 field: only read it if the plugin's struct has it.
    if (api_->struct_size < offsetof(chess_plugin_v1, annotate) + sizeof(api_->annotate) || !api_->annotate) return {};
    std::array<char, 256> buf{};
    const std::size_t n = api_->annotate(fen_before.c_str(), move.c_str(), fen_after.c_str(), buf.data(), buf.size());
    return std::string(buf.data(), std::min(n, buf.size() - 1));
}

std::expected<void, std::string> PluginHost::load(const std::filesystem::path& path) {
    // BEGIN SOLUTION(track6): dlopen (RTLD_NOW | RTLD_LOCAL), find the versioned entry symbol with dlsym, call it, and check abi_major, struct_size, name and evaluate before keeping the plugin.
    Plugin plugin;
    plugin.path_ = path;
    // RTLD_NOW: resolve every symbol now, so a plugin with a missing
    //           dependency fails here, not in the middle of a request.
    // RTLD_LOCAL: its symbols don't leak into other plugins' lookups.
    dlerror();  // clear any old error
    plugin.handle_.reset(dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL));
    if (!plugin.handle_) {
        const char* err = dlerror();
        return std::unexpected(err ? err : "dlopen failed: " + path.string());
    }
    void* sym = dlsym(plugin.handle_.get(), CHESS_PLUGIN_ENTRY_SYMBOL);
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
    if (api->struct_size < offsetof(chess_plugin_v1, evaluate) + sizeof(api->evaluate) || !api->name || !api->evaluate) {
        return std::unexpected(path.string() + ": incomplete plugin description");
    }
    const auto duplicate = std::ranges::find_if(plugins_, [&](const Plugin& p) { return p.name() == api->name; });
    if (duplicate != plugins_.end()) return std::unexpected(path.string() + ": a plugin named \"" + api->name + "\" is already loaded");
    plugin.api_ = api;
    plugins_.push_back(std::move(plugin));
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

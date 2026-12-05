// Track 12: the plugin ABI evolves without breaking old plugins (Linux only).
//
//   old_1_0.so     built against the frozen 1.0 header: must still load, and
//                  the host must not read past its struct (guard page).
//   new_1_1.so     uses every 1.1 field.
//   future_1_7.so  a newer minor than this host knows: loads, extras ignored.
//
// And the C++ wrapper is a pimpl: plugin_host.hpp no longer exposes the C
// struct, so users don't recompile when it grows.

// First, on its own: the public header must not drag the C ABI in.
#include "daemon/plugin_host.hpp"
#if defined(CHESSCPP_PLUGIN_ABI_H)
#    error "plugin_host.hpp must not include plugin_abi.h (pimpl: the C struct is an implementation detail)"
#endif

#include <gtest/gtest.h>

#include <stddef.h>
#include <stdint.h>

#include <filesystem>
#include <type_traits>
#include <utility>

#include "daemon/plugin_abi.h"

// The frozen 1.0 header, in its own namespace so both layouts can be compared.
namespace v1_0 {
#include "plugins/plugin_abi_v1_0.h"
}

namespace chess::daemon {
namespace {

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Layout: checked by the compiler. Appending is the only allowed change.
// ---------------------------------------------------------------------------
using Old = v1_0::chess_plugin_v1;
using New = ::chess_plugin_v1;
static_assert(offsetof(Old, abi_major) == offsetof(New, abi_major));
static_assert(offsetof(Old, struct_size) == offsetof(New, struct_size));
static_assert(offsetof(Old, name) == offsetof(New, name));
static_assert(offsetof(Old, description) == offsetof(New, description));
static_assert(offsetof(Old, evaluate) == offsetof(New, evaluate));
static_assert(offsetof(Old, annotate) == offsetof(New, annotate));
static_assert(offsetof(New, abi_minor) >= sizeof(Old), "1.1 fields come after every 1.0 field");
static_assert(sizeof(New) > sizeof(Old));

// Pimpl: a Plugin and a PluginHost are one pointer, whatever the ABI adds.
static_assert(sizeof(Plugin) == sizeof(void*));
static_assert(sizeof(PluginHost) == sizeof(void*));
static_assert(std::is_nothrow_move_constructible_v<Plugin> && !std::is_copy_constructible_v<Plugin>);

TEST(PluginAbi, HasFieldFollowsStructSize) {
    New p{};
    p.struct_size = static_cast<uint32_t>(sizeof(Old));
    EXPECT_TRUE(CHESS_PLUGIN_HAS_FIELD(&p, annotate));
    EXPECT_FALSE(CHESS_PLUGIN_HAS_FIELD(&p, abi_minor));
    EXPECT_FALSE(CHESS_PLUGIN_HAS_FIELD(&p, explain));
    p.struct_size = static_cast<uint32_t>(sizeof(New));
    EXPECT_TRUE(CHESS_PLUGIN_HAS_FIELD(&p, explain));
}

// ---------------------------------------------------------------------------
// Loading real plugins of each generation.
// ---------------------------------------------------------------------------
const fs::path Dir = CHESSCPP_ABI_PLUGIN_DIR;

TEST(PluginAbi, APluginBuiltAgainstAbi10StillLoads) {
    PluginHost host;
    const auto r = host.load(Dir / "old_1_0.so");
    ASSERT_TRUE(r) << r.error();
    const Plugin& p = host.plugins().front();
    EXPECT_EQ(p.name(), "old_1_0");
    EXPECT_EQ(p.abi(), (PluginAbiVersion{1, 0}));
    EXPECT_EQ(p.evaluate("8/8/8/8/8/8/8/8 w - - 0 1"), 42);
    EXPECT_EQ(p.annotate("a", "e2e4", "b"), "played e2e4");  // annotate is a 1.0 field
    // The 1.1 fields don't exist in its struct: defaults, and no crash (a
    // read past struct_size would hit the guard page and kill this test).
    EXPECT_EQ(p.version(), "");
    EXPECT_EQ(p.explain("8/8/8/8/8/8/8/8 w - - 0 1"), "");
}

TEST(PluginAbi, APluginBuiltAgainstAbi11UsesTheNewFields) {
    PluginHost host;
    const auto r = host.load(Dir / "new_1_1.so");
    ASSERT_TRUE(r) << r.error();
    const Plugin& p = host.plugins().front();
    EXPECT_EQ(p.abi(), (PluginAbiVersion{1, CHESS_PLUGIN_ABI_MINOR}));
    EXPECT_EQ(p.version(), "3.2.1");
    EXPECT_EQ(p.explain("8/8/8/8/8/8/8/8 w - - 0 1"), "always 42");
    EXPECT_EQ(p.evaluate("8/8/8/8/8/8/8/8 w - - 0 1"), 42);
}

TEST(PluginAbi, APluginFromANewerMinorLoadsAndExtrasAreIgnored) {
    PluginHost host;
    const auto r = host.load(Dir / "future_1_7.so");
    ASSERT_TRUE(r) << r.error();
    const Plugin& p = host.plugins().front();
    EXPECT_EQ(p.abi(), (PluginAbiVersion{1, 7}));
    EXPECT_EQ(p.explain("x"), "always 42");
}

TEST(PluginAbi, AllGenerationsLoadSideBySide) {
    PluginHost host;
    EXPECT_TRUE(host.load_directory(Dir).empty());
    ASSERT_EQ(host.plugins().size(), 3u);
    int total = 0;
    for (const Plugin& p : host.plugins()) total += p.evaluate("k7/8/8/8/8/8/8/7K w - - 0 1").value_or(0);
    EXPECT_EQ(total, 3 * 42);
}

TEST(PluginAbi, TheShippedMaterialPluginExplainsItself) {
    PluginHost host;
    const auto r = host.load(fs::path(CHESSCPP_PLUGIN_DIR) / "material.so");
    ASSERT_TRUE(r) << r.error();
    const Plugin& m = host.plugins().front();
    EXPECT_EQ(m.abi(), (PluginAbiVersion{1, CHESS_PLUGIN_ABI_MINOR}));
    EXPECT_EQ(m.version(), "1.1.0");
    EXPECT_EQ(m.explain("4k3/8/8/8/8/8/8/3NK3 w - - 0 1"), "White is up 3.20 pawns");
    EXPECT_EQ(m.explain("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"), "material is equal");
}

TEST(PluginAbi, HostsAndPluginsMoveWithoutReloading) {
    PluginHost a;
    ASSERT_TRUE(a.load(Dir / "new_1_1.so"));
    PluginHost b = std::move(a);  // moves one pointer; the plugin stays loaded
    ASSERT_EQ(b.plugins().size(), 1u);
    EXPECT_EQ(b.plugins().front().explain("x"), "always 42");
}

}  // namespace
}  // namespace chess::daemon

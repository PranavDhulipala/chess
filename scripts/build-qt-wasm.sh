#!/usr/bin/env bash
# Build the Qt the browser version uses: qtbase and qtwebsockets for
# WebAssembly (with threads), optimised for size and without the parts the
# app never reaches. Qt's ready-made WebAssembly build has everything on; the
# app links statically, so whatever Qt reaches on its own (accessibility,
# time-zone names, graphics-view hooks in every widget, image and style
# plugins) ends up in the download.
#
#   source ~/.local/src/emsdk/emsdk_env.sh      # emsdk 5.0.5, as Qt 6.12 wants
#   bash scripts/build-qt-wasm.sh ~/Qt/6.12.1/wasm_trimmed
#   ~/Qt/6.12.1/wasm_trimmed/bin/qt-cmake -S . -B build/wasm ...
#
# Needs a desktop Qt of the same version for the host tools (HOST_QT,
# default ~/Qt/<version>/gcc_64), cmake, make (or CMAKE_GENERATOR=Ninja),
# curl and xz.
# The sources are checked against pinned SHA-256 sums.
set -euo pipefail

prefix="${1:?usage: build-qt-wasm.sh <install prefix>}"
version="${QT_VERSION:-6.12.1}"
host_qt="${HOST_QT:-$HOME/Qt/$version/gcc_64}"
work="${WORK:-$HOME/.cache/qt-wasm-build}"
jobs="${JOBS:-$(nproc)}"
generator="${CMAKE_GENERATOR:-Unix Makefiles}"
url="https://download.qt.io/official_releases/qt/${version%.*}/$version/submodules"

declare -A sha256=(
    [qtbase]=cd837bb9fd631e20439a04eaa0c2f252f19ad92fdf5adf10229d0fbc2fab2d53
    [qtwebsockets]=a8d91e4649b22e9f606eb1f363a10f77ac82d1c22945d5ff3c88a8f7410a0d8e
)
[[ "$version" == 6.12.1 ]] || { echo "pin the SHA-256 sums for Qt $version first" >&2; exit 1; }
command -v emcc >/dev/null || { echo "emcc not found: source emsdk_env.sh first" >&2; exit 1; }
[[ -x "$host_qt/bin/qmake" || -x "$host_qt/bin/qtpaths" ]] || { echo "no host Qt in $host_qt (set HOST_QT)" >&2; exit 1; }

mkdir -p "$work"
fetch() {
    local module="$1" archive="$1-everywhere-src-$version.tar.xz"
    [[ -d "$work/$module-src" ]] && return
    curl -fL --retry 3 -o "$work/$archive" "$url/$archive"
    echo "${sha256[$module]}  $work/$archive" | sha256sum -c -
    mkdir -p "$work/$module-src"
    tar -xJf "$work/$archive" -C "$work/$module-src" --strip-components=1
    rm "$work/$archive"
}
fetch qtbase
fetch qtwebsockets

# What goes. Each is unused by the app but reached by Qt on its own (or a
# module we don't link: dropping it saves build time).
off=(
    # Hardening checks for code that runs in the browser's sandbox anyway.
    trivial_auto_var_init_pattern libcpp_hardening
    # Core: time zones (QDateTime still has UTC and local time), the
    # freedesktop MIME database, IPC.
    timezone timezone_locale timezone_tzdb mimetype sharedmemory systemsemaphore
    # Gui: document formats, image formats the app never reads, screen readers
    # (the board is a custom widget they can't read), desktop integration.
    # XPM stays: drag and drop needs it (screenshots dropped on the editor).
    accessibility textmarkdownreader textmarkdownwriter textodfwriter pdf
    imageformat_ppm imageformat_xbm gif ico movie
    undocommand undostack undogroup sessionmanager systemtrayicon whatsthis tabletevent
    # Widgets: hooks every widget carries, and widgets the app doesn't show.
    # The Windows style stays: style sheets are built on it.
    graphicsview graphicseffect effects calendarwidget datetimeedit mdiarea
    dockwidget toolbar statusbar splashscreen sizegrip lcdnumber dial keysequenceedit
    fontcombobox columnview tablewidget syntaxhighlighter textbrowser fontdialog colordialog
    inputdialog wizard errormessage progressdialog
    # Network: the browser does TLS for wss://; no sockets, DNS or proxies of our own.
    ssl networkdiskcache dnslookup udpsocket localserver networkproxy
    # Modules the app doesn't link.
    sql printsupport concurrent
)
flags=()
for f in "${off[@]}"; do flags+=("-no-feature-$f"); done

build="$work/qtbase-build"
mkdir -p "$build"
# Features are cached: start from the list above, not the last run's.
rm -f "$build/CMakeCache.txt"
(cd "$build" && "$work/qtbase-src/configure" \
    -qt-host-path "$host_qt" -platform wasm-emscripten -feature-thread -cmake-generator "$generator" \
    -prefix "$prefix" -release -optimize-size -nomake examples -nomake tests \
    "${flags[@]}")
cmake --build "$build" --parallel "$jobs"
cmake --install "$build"

build="$work/qtwebsockets-build"
mkdir -p "$build"
(cd "$build" && "$prefix/bin/qt-configure-module" "$work/qtwebsockets-src")
cmake --build "$build" --parallel "$jobs"
cmake --install "$build"
echo "Qt for WebAssembly in $prefix"

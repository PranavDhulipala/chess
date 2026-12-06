#!/usr/bin/env bash
# Build Stockfish from the submodule in third_party/stockfish (pinned to
# Stockfish 17, the version the tests' score expectations were written for).
#
#   git submodule update --init third_party/stockfish
#   bash tools/build-stockfish.sh          # ARCH=native by default
#   ARCH=x86-64-avx2 bash tools/build-stockfish.sh
#
# The binary lands in third_party/stockfish/src/stockfish. Configure CMake
# afterwards (with CHESSCPP_STOCKFISH unset) and it is picked up for the tests
# and copied next to the app. Needs make and g++ (or clang++); the first build
# downloads the NNUE networks Stockfish embeds (curl or wget).
# On Windows, use MSYS2 (mingw64) or keep a prebuilt Stockfish and set
# CHESSCPP_STOCKFISH instead.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
src="$root/third_party/stockfish/src"

if [[ ! -f "$src/Makefile" ]]; then
    echo "The submodule is empty. Run: git submodule update --init third_party/stockfish" >&2
    exit 1
fi

arch="${ARCH:-native}"
jobs="$(nproc 2>/dev/null || echo 4)"
make -C "$src" -j"$jobs" build ARCH="$arch"
"$src/stockfish" bench 2>&1 | tail -n 3
echo "Built: $src/stockfish"

#!/usr/bin/env bash
# Installs everything ChessCpp needs on Ubuntu 24.04 (native or WSL).
# Run once:  bash tools/setup-ubuntu.sh
set -euo pipefail

sudo apt-get update
sudo apt-get install -y \
    build-essential g++-14 gcc-14 clang clang-tidy clang-format lld \
    cmake ninja-build pkg-config ccache git python3 python3-dev python3-venv python3-pip \
    gdb valgrind strace ltrace \
    libgtest-dev libgmock-dev libbenchmark-dev \
    libasio-dev libsqlite3-dev sqlite3 nlohmann-json3-dev libssl-dev \
    libpqxx-dev libprotobuf-dev protobuf-compiler libgrpc++-dev protobuf-compiler-grpc \
    libsystemd-dev \
    qt6-base-dev qt6-base-dev-tools libgl1-mesa-dev \
    stockfish

# Make GCC 14 the default C++ compiler for CMake.
sudo update-alternatives --install /usr/bin/g++ g++ /usr/bin/g++-14 140
sudo update-alternatives --install /usr/bin/gcc gcc /usr/bin/gcc-14 140

echo
g++ --version | head -1
cmake --version | head -1
echo "Stockfish: $(command -v stockfish || ls /usr/games/stockfish)"
echo "Done. Build with: cmake --preset linux-gcc && cmake --build --preset linux-gcc && ctest --preset linux-gcc"

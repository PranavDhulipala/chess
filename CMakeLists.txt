cmake_minimum_required(VERSION 3.24)
project(Chess VERSION 0.2.0 LANGUAGES CXX)

# Modern C++: C++23, no compiler-specific extensions.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CHESS_BUILD_APP "Build the Qt 6 desktop app (needs Qt 6)" ON)
# The browser build (Qt for WebAssembly, web/): the app with our own engine
# only. No Stockfish (browsers can't start a child process), no language
# model, no trainer, no command-line programs, no tests. On with Emscripten.
option(CHESS_WEB "Build the lite browser version (Qt for WebAssembly)" OFF)
if(EMSCRIPTEN)
    set(CHESS_WEB ON)
    # Every object must be built for shared memory, not only the ones that
    # link Threads: the engine searches on worker threads.
    add_compile_options(-pthread)
endif()
set(CHESS_STOCKFISH "" CACHE FILEPATH
    "Optional: a Stockfish executable to copy next to the app and to use in tests")
# If nothing names a Stockfish, use the one built from the submodule
# (third_party/stockfish, pinned to Stockfish 17) by scripts/build-stockfish.sh.
if(NOT CHESS_STOCKFISH AND NOT DEFINED ENV{CHESS_STOCKFISH})
    foreach(_sf stockfish stockfish.exe)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stockfish/src/${_sf}")
            set(CHESS_STOCKFISH "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stockfish/src/${_sf}"
                CACHE FILEPATH "Stockfish built from the submodule" FORCE)
            message(STATUS "Stockfish: ${CHESS_STOCKFISH} (submodule)")
            break()
        endif()
    endforeach()
endif()

# Sanitizers, coverage, clang-tidy and hardening. Before any target is created.
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(ChessBuildOptions)

# Link-time optimization for every target (Release builds benefit most).
option(CHESS_LTO "Build with link-time optimization (IPO/LTCG)" OFF)
if(CHESS_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _ipo_ok OUTPUT _ipo_msg LANGUAGES CXX)
    if(_ipo_ok)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
        message(STATUS "CHESS_LTO: link-time optimization enabled")
    else()
        message(WARNING "CHESS_LTO: not supported by this toolchain: ${_ipo_msg}")
    endif()
endif()

# Warnings for our own targets (not for third-party code).
add_library(chess_warnings INTERFACE)
if(MSVC)
    # /W4: high warning level, /permissive-: strict standard conformance,
    # /utf-8: source files are UTF-8
    target_compile_options(chess_warnings INTERFACE /W4 /permissive- /utf-8)
    # std::getenv is fine for us; MSVC would rather we used _dupenv_s.
    target_compile_definitions(chess_warnings INTERFACE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(chess_warnings INTERFACE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Libraries. Dependencies only point "inward":  ui -> app -> engine -> core
# ---------------------------------------------------------------------------

# chess_core: the rules of chess. No UI, no engine, no dependencies.
add_library(chess_core STATIC
    src/core/types.cpp
    src/core/position.cpp
    src/core/notation.cpp
    src/core/game.cpp
    src/core/perft.cpp
    src/core/pgn.cpp
    src/core/validate.cpp
)
target_include_directories(chess_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(chess_core PUBLIC cxx_std_23)
target_link_libraries(chess_core PUBLIC chess_warnings)

# chess_engine: talking to engines (UCI over pipes), threads and queues.
find_package(Threads REQUIRED)
add_library(chess_engine
    src/engine/search_request.cpp
    src/engine/uci.cpp
)
if(NOT CHESS_WEB)  # Stockfish runs as a child process
    target_sources(chess_engine PRIVATE src/platform/process.cpp src/engine/uci_engine.cpp)
endif()
target_link_libraries(chess_engine PUBLIC chess_core Threads::Threads)

# chess_app: application logic without any UI (coach, game controller, plans,
# clocks, undo/redo, settings). No Qt: tested with fake engines.
add_library(chess_app
    src/app/coach.cpp
    src/app/clock.cpp
    src/app/commands.cpp
    src/app/game_controller.cpp
    src/app/game_file.cpp
    src/app/game_review.cpp
    src/app/json.cpp
    src/app/new_game.cpp
    src/app/plan.cpp
    src/app/strategy.cpp
    src/app/ranking.cpp
    src/app/settings.cpp
)
target_link_libraries(chess_app PUBLIC chess_engine)

add_subdirectory(src/llm)     # strategies in words: planner, judge, commentator (no Qt)
add_subdirectory(src/online)  # playing a friend: invite, signed messages, the session (no Qt)

# Our own engine (chess_search, chess_own_engine).
add_subdirectory(src/search)

# The NNUE evaluator (chess_nnue, optional CUDA backend) and its trainer.
add_subdirectory(src/nnue)

# Screenshot to position (chess_vision, no Qt) and its trainer, vision_train.
add_subdirectory(src/vision)

# ---------------------------------------------------------------------------
# The Qt 6 desktop app
# ---------------------------------------------------------------------------
if(CHESS_BUILD_APP)
    find_package(Qt6 6.4 QUIET COMPONENTS Widgets Network WebSockets)
    if(NOT Qt6_FOUND)
        message(WARNING "Qt 6 (Widgets, Network, WebSockets) not found: skipping the desktop app. "
                        "Set CMAKE_PREFIX_PATH to your Qt install, or -DCHESS_BUILD_APP=OFF.")
    else()
        # Online play's transport: MQTT-C (C, vendored) over Qt WebSockets.
        enable_language(C)
        add_subdirectory(third_party/mqtt-c)
        add_subdirectory(src/net)
        add_subdirectory(src/ui)
    endif()
endif()

# Tests: tests/<area>/, one program per area (see tests/CMakeLists.txt).
if(NOT CHESS_WEB)
    enable_testing()
    add_subdirectory(tests)
endif()

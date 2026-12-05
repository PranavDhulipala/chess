cmake_minimum_required(VERSION 3.24)
project(ChessCpp VERSION 0.2.0 LANGUAGES CXX)

# Modern C++: C++23, no compiler-specific extensions.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CHESSCPP_BUILD_APP "Build the Qt 6 desktop app (needs Qt 6)" ON)
set(CHESSCPP_STOCKFISH "" CACHE FILEPATH
    "Optional: a Stockfish executable to copy next to the app and to use in tests")

# Track 11: hardening flags (CHESSCPP_HARDEN), reproducible builds
# (CHESSCPP_REPRODUCIBLE) and fuzzing (CHESSCPP_FUZZ). All off by default;
# they apply to every target defined after this point.
include(cmake/hardening.cmake)
include(cmake/reproducible.cmake)
include(cmake/fuzzing.cmake)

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
add_library(chess_core
    src/core/types.cpp
    src/core/position.cpp
    src/core/notation.cpp
    src/core/game.cpp
    src/core/perft.cpp
    src/core/pgn.cpp
)
target_include_directories(chess_core PUBLIC src)
target_link_libraries(chess_core PUBLIC chess_warnings)

# chess_engine: talking to engines (UCI over pipes), threads and queues.
find_package(Threads REQUIRED)
add_library(chess_engine
    src/platform/process.cpp
    src/engine/uci.cpp
    src/engine/uci_engine.cpp
)
# chess_security (track 11, src/security) is a leaf like chess_core: input
# limits for engine output and the optional sandbox for the engine process.
target_link_libraries(chess_engine PUBLIC chess_core chess_security Threads::Threads)

# chess_app: application logic without any UI (coach, game and lesson
# controllers, clocks, undo/redo, settings). No Qt: tested with fake engines.
add_library(chess_app
    src/app/coach.cpp
    src/app/clock.cpp
    src/app/commands.cpp
    src/app/game_controller.cpp
    src/app/lesson_controller.cpp
    src/app/ranking.cpp
    src/app/settings.cpp
)
target_link_libraries(chess_app PUBLIC chess_engine)

# chess_async (+ chess_asio_engine if Asio is installed): track 5.
add_subdirectory(src/async)

# ---------------------------------------------------------------------------
# Command-line tools
# ---------------------------------------------------------------------------
add_executable(chess_perft apps/perft_cli.cpp)
target_link_libraries(chess_perft PRIVATE chess_core)

# Labs: small programs with a bug on purpose, to catch with tools (docs/labs/).
add_executable(lab_dangling_reference labs/track02/dangling_reference.cpp)
target_link_libraries(lab_dangling_reference PRIVATE chess_core)

# ---------------------------------------------------------------------------
# Tests. Each test program is labelled with its track: ctest -L track4
# ---------------------------------------------------------------------------
enable_testing()

# GoogleTest: from vcpkg (or any install) if available, otherwise downloaded at configure time.
find_package(GTest CONFIG QUIET)
if(NOT GTest_FOUND)
    include(FetchContent)
    FetchContent_Declare(googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP ON)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
endif()
include(GoogleTest)

# chess_test(<name> <track label> <sources...>): a GoogleTest program whose
# tests are registered one by one with CTest and labelled with their track.
function(chess_test name track)
    add_executable(${name} ${ARGN})
    target_include_directories(${name} PRIVATE tests)
    target_link_libraries(${name} PRIVATE chess_app GTest::gtest_main)
    set(_env "")
    if(CHESSCPP_STOCKFISH)
        set(_env "CHESSCPP_STOCKFISH=${CHESSCPP_STOCKFISH}")
    endif()
    gtest_discover_tests(${name}
        PROPERTIES LABELS ${track} ENVIRONMENT "${_env}"
        DISCOVERY_TIMEOUT 60)
endfunction()
chess_test(chess_tests track0 tests/core_tests.cpp)
chess_test(engine_tests track4 tests/engine_tests.cpp)
chess_test(async_tests track5 tests/async_tests.cpp)
target_link_libraries(async_tests PRIVATE chess_async)
if(CHESSCPP_HAS_ASIO)
    chess_test(asio_engine_tests track5 tests/asio_engine_tests.cpp)
    target_link_libraries(asio_engine_tests PRIVATE chess_asio_engine)
    add_executable(hung_engine tests/hung_engine.cpp)  # a UCI engine that hangs on "go"
    target_compile_definitions(asio_engine_tests PRIVATE CHESSCPP_HUNG_ENGINE="$<TARGET_FILE:hung_engine>")
    add_dependencies(asio_engine_tests hung_engine)
endif()
chess_test(app_tests track7
    tests/app_tests.cpp
    tests/clock_tests.cpp
    tests/game_controller_tests.cpp
    tests/lesson_controller_tests.cpp)

# Track 12: persistence (chess_storage, chess_db, storage_tests); needs SQLite.
add_subdirectory(src/storage)
chess_test(language_tests track1 tests/language_tests.cpp tests/pgn_tests.cpp)
chess_test(memory_tests track2 tests/memory_tests.cpp)

# Track 11: security (chess_security, chess_tls, security_tests), fuzz targets
# (replayed as ordinary tests without libFuzzer) and the fuzzing lab.
add_subdirectory(src/security)
add_subdirectory(fuzz)

# Microbenchmarks (Google Benchmark, optional: skipped if it isn't installed).
add_subdirectory(benchmarks)

# ---------------------------------------------------------------------------
# The Qt 6 desktop app
# ---------------------------------------------------------------------------
if(CHESSCPP_BUILD_APP)
    find_package(Qt6 6.4 QUIET COMPONENTS Widgets)
    if(NOT Qt6_FOUND)
        message(WARNING "Qt 6 not found: skipping the desktop app. "
                        "Set CMAKE_PREFIX_PATH to your Qt install, or -DCHESSCPP_BUILD_APP=OFF.")
    else()
        add_subdirectory(src/ui)
        target_link_libraries(chesscpp PRIVATE chess_version)  # track 11: version in crash reports
    endif()
endif()

# ---------------------------------------------------------------------------
# Track 6: Linux systems programming: the chess_analyzerd daemon, plugins,
# client, tests and the .deb package. Linux only.
# ---------------------------------------------------------------------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_subdirectory(src/daemon)
    include(cmake/packaging.cmake)
    # Track 11: the daemon protocol fuzz target and its input-limit tests.
    chess_fuzz_target(fuzz_daemon_protocol fuzz/fuzz_daemon_protocol.cpp fuzz/corpus/daemon_protocol chess_daemon)
    target_sources(security_tests PRIVATE tests/daemon_limits_tests.cpp)
    target_link_libraries(security_tests PRIVATE chess_daemon)
    target_link_libraries(chess_analyzerd PRIVATE chess_version)  # the version goes into crash reports
endif()

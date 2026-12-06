cmake_minimum_required(VERSION 3.24)
project(ChessCpp VERSION 0.2.0 LANGUAGES CXX)

# Modern C++: C++23, no compiler-specific extensions.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CHESSCPP_BUILD_APP "Build the Qt 6 desktop app (needs Qt 6)" ON)
set(CHESSCPP_STOCKFISH "" CACHE FILEPATH
    "Optional: a Stockfish executable to copy next to the app and to use in tests")
# If nothing names a Stockfish, use the one built from the submodule
# (third_party/stockfish, pinned to Stockfish 17) by tools/build-stockfish.sh.
if(NOT CHESSCPP_STOCKFISH AND NOT DEFINED ENV{CHESSCPP_STOCKFISH})
    foreach(_sf stockfish stockfish.exe)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stockfish/src/${_sf}")
            set(CHESSCPP_STOCKFISH "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stockfish/src/${_sf}"
                CACHE FILEPATH "Stockfish built from the submodule" FORCE)
            message(STATUS "Stockfish: ${CHESSCPP_STOCKFISH} (submodule)")
            break()
        endif()
    endforeach()
endif()
option(CHESSCPP_SHARED "Build chess_core as a shared library (DLL / .so) instead of a static one" OFF)
option(CHESSCPP_BUILD_LABS "Build the standalone labs in labs/ (track 3: ODR and ABI demos)" OFF)

# Track 3: sanitizers, coverage, clang-tidy, fuzzing; track 11: hardening and
# reproducible builds. Before any target is created.
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(ChessBuildOptions)
include(GNUInstallDirs)

if(CHESSCPP_SHARED)
    # Windows finds DLLs next to the .exe (there is no rpath), so put every
    # program and DLL in one folder; otherwise the tests could not start.
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()

# Track 10: link-time optimization for every target (Release builds benefit most).
option(CHESSCPP_LTO "Build with link-time optimization (IPO/LTCG)" OFF)
if(CHESSCPP_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _ipo_ok OUTPUT _ipo_msg LANGUAGES CXX)
    if(_ipo_ok)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
        message(STATUS "CHESSCPP_LTO: link-time optimization enabled")
    else()
        message(WARNING "CHESSCPP_LTO: not supported by this toolchain: ${_ipo_msg}")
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
# Static by default; -DCHESSCPP_SHARED=ON builds a DLL / .so (track 3).
if(CHESSCPP_SHARED)
    set(_chess_core_kind SHARED)
else()
    set(_chess_core_kind STATIC)
endif()
add_library(chess_core ${_chess_core_kind}
    src/core/types.cpp
    src/core/position.cpp
    src/core/position_variant.cpp
    src/core/notation.cpp
    src/core/game.cpp
    src/core/perft.cpp
    src/core/pgn.cpp
    src/core/check.cpp
    src/core/validate.cpp
)
add_library(chess::core ALIAS chess_core)  # the same name users of the installed package see
# Build tree: headers come from src/. Installed: from <prefix>/include.
target_include_directories(chess_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(chess_core PUBLIC cxx_std_23)
# Our warning flags are for our own build only, not for users of the package.
target_link_libraries(chess_core PUBLIC $<BUILD_INTERFACE:chess_warnings>)
if(NOT CHESSCPP_SHARED)
    target_compile_definitions(chess_core PUBLIC CHESS_CORE_STATIC)  # see src/core/export.hpp
endif()
set_target_properties(chess_core PROPERTIES
    EXPORT_NAME core                 # chess::core when installed
    CXX_VISIBILITY_PRESET hidden     # ELF: export only what CHESS_CORE_API marks
    VISIBILITY_INLINES_HIDDEN ON
    VERSION ${PROJECT_VERSION}       # libchess_core.so.0.2
    SOVERSION ${PROJECT_VERSION_MAJOR}
    DEBUG_POSTFIX d)                 # Debug and Release libraries can be installed side by side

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
    src/app/board_input.cpp
    src/app/coach.cpp
    src/app/clock.cpp
    src/app/commands.cpp
    src/app/game_controller.cpp
    src/app/game_mode.cpp
    src/app/handicap.cpp
    src/app/json.cpp
    src/app/lesson_controller.cpp
    src/app/new_game.cpp
    src/app/practice.cpp
    src/app/practice_view.cpp
    src/app/puzzle_run.cpp
    src/app/ranking.cpp
    src/app/settings.cpp
)
target_link_libraries(chess_app PUBLIC chess_engine)

# chess_async (+ chess_asio_engine if Asio is installed): track 5.
add_subdirectory(src/async)

# Track 9: our own engine (chess_search, chess_own_engine) and matches (chess_match_lib).
add_subdirectory(src/search)
add_subdirectory(src/match)
# Track 10D: self-play data for retraining the NNUE.
add_subdirectory(src/selfplay)

# Track 3: `cmake --install` support and the chessConfig.cmake package files.
include(ChessInstall)

# ---------------------------------------------------------------------------
# Command-line tools
# ---------------------------------------------------------------------------
add_executable(chess_perft apps/perft_cli.cpp)
target_link_libraries(chess_perft PRIVATE chess_core)

# Track 9: our engine as a UCI program, and the match runner.
add_executable(chesscpp_engine apps/chesscpp_engine.cpp)
target_link_libraries(chesscpp_engine PRIVATE chess_search)
add_executable(chess_match apps/chess_match.cpp)
target_link_libraries(chess_match PRIVATE chess_match_lib chess_own_engine)
add_executable(chess_selfplay apps/chess_selfplay.cpp)  # track 10D
target_link_libraries(chess_selfplay PRIVATE chess_selfplay_lib)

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

# chess_test(<name> <track label> [GMOCK] [TIMEOUT <seconds>] <sources...>): a
# GoogleTest program whose tests are registered one by one with CTest,
# labelled with their track, and killed after TIMEOUT seconds (default 60).
# GMOCK: link gmock_main instead of gtest_main. (Never both: with vcpkg's
# DLLs, gmock.dll carries its own copy of gtest, and tests registered in one
# copy are invisible to the main() of the other. See docs/labs/track03.md.)
function(chess_test name track)
    cmake_parse_arguments(PARSE_ARGV 2 arg "GMOCK" "TIMEOUT;RESOURCE_LOCK" "")
    if(NOT arg_TIMEOUT)
        set(arg_TIMEOUT 60)
    endif()
    add_executable(${name} ${arg_UNPARSED_ARGUMENTS})
    target_include_directories(${name} PRIVATE tests)
    if(arg_GMOCK)
        target_link_libraries(${name} PRIVATE chess_app GTest::gmock_main)
    else()
        target_link_libraries(${name} PRIVATE chess_app GTest::gtest_main)
    endif()
    set(_env "")
    if(CHESSCPP_STOCKFISH)
        set(_env "CHESSCPP_STOCKFISH=${CHESSCPP_STOCKFISH}")
    endif()
    set(_lock "")
    if(arg_RESOURCE_LOCK)  # tests sharing one external resource (a database) run one at a time
        set(_lock RESOURCE_LOCK ${arg_RESOURCE_LOCK})
    endif()
    gtest_discover_tests(${name}
        PROPERTIES LABELS ${track} ENVIRONMENT "${_env}" TIMEOUT ${arg_TIMEOUT} ${_lock}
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
# Track 12, part 2: production operations (chess_ops: logs, metrics, traces,
# config, flags, health; chess_ops_server: instrumented repository, engine
# monitor). Needs nlohmann-json; prometheus-cpp and opentelemetry-cpp optional.
add_subdirectory(src/ops)
# Track 8: networking (chess_net, chess_server, chess_client); needs Asio,
# OpenSSL, nlohmann-json and chess_storage. The gRPC parts need gRPC (Linux).
add_subdirectory(src/net)
if(CHESSCPP_HAS_NET)
    find_package(OpenSSL REQUIRED)  # the tests make their certificates with it
    chess_test(net_tests track8
        tests/net_codec_tests.cpp
        tests/net_service_tests.cpp
        tests/net_server_tests.cpp
        tests/net_misc_tests.cpp)
    target_link_libraries(net_tests PRIVATE chess_net OpenSSL::SSL OpenSSL::Crypto)
    if(MSVC)
        target_compile_options(net_tests PRIVATE /bigobj)
    endif()
    if(CHESSCPP_HAS_PROTOBUF)
        target_link_libraries(net_tests PRIVATE chess_net_proto)
        target_compile_definitions(net_tests PRIVATE CHESSCPP_HAS_PROTOBUF=1)
    endif()
    if(CHESSCPP_HAS_GRPC)
        chess_test(grpc_tests track8 tests/net_grpc_tests.cpp)
        target_link_libraries(grpc_tests PRIVATE chess_grpc_analysis)
    endif()
endif()
# Track 12, part 2: operations (src/ops) and the server's production features.
if(TARGET chess_ops_server)
    chess_test(ops_tests track12 tests/ops_tests.cpp)
    target_link_libraries(ops_tests PRIVATE chess_ops_server)
    find_package(nlohmann_json CONFIG REQUIRED)
    target_link_libraries(ops_tests PRIVATE nlohmann_json::nlohmann_json)
endif()
if(CHESSCPP_HAS_NET)
    chess_test(net_ops_tests track12 tests/net_evolution_tests.cpp tests/net_ops_tests.cpp)
    target_link_libraries(net_ops_tests PRIVATE chess_net chess_ops_server OpenSSL::SSL OpenSSL::Crypto)
    if(MSVC)
        target_compile_options(net_ops_tests PRIVATE /bigobj)
    endif()
endif()

# Putting it together (track 7 glue): the app's game database and online play,
# Qt-free and tested here; the Qt app links them when they were built.
if(TARGET chess_storage)
    add_library(chess_app_games src/app/games_controller.cpp)
    target_link_libraries(chess_app_games PUBLIC chess_app chess_storage)
    chess_test(app_games_tests track7 tests/app_games_tests.cpp)
    target_link_libraries(app_games_tests PRIVATE chess_app_games)
endif()
if(CHESSCPP_HAS_NET)
    add_library(chess_app_online src/app/online_game_controller.cpp)
    target_link_libraries(chess_app_online PUBLIC chess_app PRIVATE chess_net)
    if(MSVC)
        target_compile_options(chess_app_online PRIVATE /bigobj)
    endif()
    chess_test(app_online_tests track7 TIMEOUT 120 tests/app_online_tests.cpp)
    target_link_libraries(app_online_tests PRIVATE chess_app_online chess_net OpenSSL::SSL OpenSSL::Crypto)
    if(MSVC)
        target_compile_options(app_online_tests PRIVATE /bigobj)
    endif()
endif()

chess_test(language_tests track1 tests/language_tests.cpp tests/pgn_tests.cpp)
chess_test(memory_tests track2 tests/memory_tests.cpp)
chess_test(search_tests track9 tests/search_tests.cpp tests/match_tests.cpp tests/search_nnue_tests.cpp)
chess_test(selfplay_tests track10 tests/selfplay_tests.cpp)
target_link_libraries(selfplay_tests PRIVATE chess_selfplay_lib)
target_link_libraries(search_tests PRIVATE chess_own_engine chess_match_lib)
target_compile_definitions(search_tests PRIVATE CHESSCPP_ENGINE_EXE="$<TARGET_FILE:chesscpp_engine>")
add_dependencies(search_tests chesscpp_engine)

# Track 10: the NNUE evaluator (chess_nnue, optional CUDA backend, nnue_tests)
# and the Python bindings (module `chesscpp`, if pybind11 is found).
add_subdirectory(src/nnue)
add_subdirectory(src/python)

# Track 11: security (chess_security, chess_tls, security_tests). Its fuzz
# targets and the fuzzing lab are in fuzz/ (added below with track 3's).
add_subdirectory(src/security)
if(CHESSCPP_HAS_NET)
    # The limits and TLS settings track 11 added to chess_server's stack.
    target_sources(security_tests PRIVATE tests/net_limits_tests.cpp)
    target_link_libraries(security_tests PRIVATE chess_net OpenSSL::SSL)
    if(MSVC)
        target_compile_options(security_tests PRIVATE /bigobj)
    endif()
endif()

# Microbenchmarks (Google Benchmark, optional: skipped if it isn't installed).
add_subdirectory(benchmarks)

# Track 3: testing in depth (fixtures, parameterized, death, mocks,
# properties, golden files), the fuzz corpus replay, the CLI end to end, and
# the installed package used from another project.
chess_test(track3_tests track3 GMOCK TIMEOUT 120
    tests/perft_suite_tests.cpp
    tests/property_tests.cpp
    tests/robustness_tests.cpp
    tests/mock_engine_tests.cpp
    tests/golden_tests.cpp)
target_compile_definitions(track3_tests PRIVATE
    CHESSCPP_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")

add_subdirectory(fuzz)

# Track 13: game modes, variants and practice. variant_tests: the rules in
# chess_core (perft against published numbers) and the engines (own engine,
# Stockfish 960); practice_tests: scenarios, handicaps, game modes.
chess_test(variant_tests track13 TIMEOUT 180 tests/variant_tests.cpp tests/variant_engine_tests.cpp)
target_link_libraries(variant_tests PRIVATE chess_own_engine)
chess_test(practice_tests track13 TIMEOUT 600 tests/practice_tests.cpp)
target_link_libraries(practice_tests PRIVATE chess_own_engine)
target_compile_definitions(practice_tests PRIVATE CHESSCPP_DATA_DIR="${PROJECT_SOURCE_DIR}/data")
# Track 13, part 2: the app logic behind the new screens (new game options,
# handicap editor, drops and 960 clicks, practice progress, puzzle-run score,
# the variant router, variant endings in the GameController).
chess_test(play_modes_tests track13 tests/play_modes_tests.cpp)
target_compile_definitions(play_modes_tests PRIVATE CHESSCPP_DATA_DIR="${PROJECT_SOURCE_DIR}/data")

# End to end: run the real program, check what it prints. PASS_REGULAR_EXPRESSION
# replaces the exit-code check, so error paths can be tested too.
add_test(NAME cli.perft_startpos COMMAND chess_perft 3)
add_test(NAME cli.perft_rejects_bad_depth COMMAND chess_perft 1e9)
add_test(NAME cli.perft_rejects_bad_fen COMMAND chess_perft 2 not a fen)
set_tests_properties(cli.perft_startpos PROPERTIES PASS_REGULAR_EXPRESSION "Nodes searched: 8902")
set_tests_properties(cli.perft_rejects_bad_depth PROPERTIES PASS_REGULAR_EXPRESSION "usage: chess_perft")
set_tests_properties(cli.perft_rejects_bad_fen PROPERTIES PASS_REGULAR_EXPRESSION "Invalid FEN")
set_tests_properties(cli.perft_startpos cli.perft_rejects_bad_depth cli.perft_rejects_bad_fen
    PROPERTIES LABELS "track3;e2e" TIMEOUT 30)

# Integration: install the package and build examples/consumer against it.
# Sanitizer and coverage builds would need the same flags in the consumer: skipped there.
if(NOT CHESSCPP_SANITIZERS AND NOT CHESSCPP_COVERAGE)
    get_property(_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if(_multi_config)
        set(_consumer_config "$<CONFIG>")
    elseif(CMAKE_BUILD_TYPE)
        set(_consumer_config "${CMAKE_BUILD_TYPE}")
    else()
        set(_consumer_config "Release")
    endif()
    add_test(NAME install.consumer
        COMMAND "${CMAKE_COMMAND}"
            "-DBUILD_DIR=${CMAKE_BINARY_DIR}"
            "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
            "-DWORK_DIR=${CMAKE_BINARY_DIR}/consumer-test"
            "-DCONFIG=${_consumer_config}"
            "-DGENERATOR=${CMAKE_GENERATOR}"
            "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
            "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/RunConsumerTest.cmake")
    set_tests_properties(install.consumer PROPERTIES LABELS "track3;integration" TIMEOUT 300)
endif()

# Standalone labs (track 3: ODR violation, ABI break). Off by default.
if(CHESSCPP_BUILD_LABS)
    add_subdirectory(labs/track03)
endif()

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

# Track 12, API design: public API checks, deprecation, plugin ABI 1.1, tools/abi_check.sh.
add_subdirectory(tests/api)

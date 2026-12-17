# Tests: one GoogleTest program per area, each test labelled with its area,
# so `ctest -L search` runs one area. Labels: core engine app llm online search nnue vision ui.

# GoogleTest: from vcpkg (or any install) if available, otherwise downloaded at configure time.
find_package(GTest CONFIG QUIET)
if(NOT GTest_FOUND)
    include(FetchContent)
    FetchContent_Declare(googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP ON)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    # clang-tidy checks our code, not GoogleTest's.
    set(chess_tidy "${CMAKE_CXX_CLANG_TIDY}")
    unset(CMAKE_CXX_CLANG_TIDY)
    FetchContent_MakeAvailable(googletest)
    set(CMAKE_CXX_CLANG_TIDY "${chess_tidy}")
endif()
include(GoogleTest)

# chess_test(<name> <label> [GMOCK] [TIMEOUT <seconds>] <sources...>): a
# GoogleTest program whose tests are registered one by one with CTest,
# labelled with their area, and killed after TIMEOUT seconds (default 60).
# GMOCK: link gmock_main instead of gtest_main. (Never both: with vcpkg's
# DLLs, gmock.dll carries its own copy of gtest, and tests registered in one
# copy are invisible to the main() of the other.)
function(chess_test name label)
    cmake_parse_arguments(PARSE_ARGV 2 arg "GMOCK" "TIMEOUT" "")
    if(NOT arg_TIMEOUT)
        set(arg_TIMEOUT 60)
    endif()
    add_executable(${name} ${arg_UNPARSED_ARGUMENTS})
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/support")
    if(arg_GMOCK)
        target_link_libraries(${name} PRIVATE chess_app GTest::gmock_main)
    else()
        target_link_libraries(${name} PRIVATE chess_app GTest::gtest_main)
    endif()
    set(_env "")
    if(CHESS_STOCKFISH)
        set(_env "CHESS_STOCKFISH=${CHESS_STOCKFISH}")
    endif()
    gtest_discover_tests(${name}
        PROPERTIES LABELS ${label} ENVIRONMENT "${_env}" TIMEOUT ${arg_TIMEOUT}
        DISCOVERY_TIMEOUT 60)
endfunction()

# The rules: FEN, SAN, PGN, perft, make/unmake, hostile input, golden files,
# and properties checked over random games.
chess_test(core_tests core TIMEOUT 120
    core/core_tests.cpp
    core/types_tests.cpp
    core/pgn_tests.cpp
    core/perft_suite_tests.cpp
    core/property_tests.cpp
    core/robustness_tests.cpp
    core/golden_tests.cpp)
target_compile_definitions(core_tests PRIVATE
    CHESS_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/core/golden")
# Replaces the global operator new/delete to count allocations, so it is a
# program of its own.
chess_test(memory_tests core core/memory_tests.cpp)

chess_test(engine_tests engine GMOCK engine/engine_tests.cpp engine/mock_engine_tests.cpp)

chess_test(app_tests app
    app/app_tests.cpp
    app/clock_tests.cpp
    app/game_controller_tests.cpp
    app/game_review_tests.cpp
    app/new_game_tests.cpp
    app/plan_tests.cpp
    app/strategy_tests.cpp)

# The language model's side of strategies in words, with a scripted fake
# model: no Ollama needed.
chess_test(llm_tests llm llm/llm_tests.cpp)
target_link_libraries(llm_tests PRIVATE chess_llm)

# Online play: invites, signed messages and two sessions over an in-memory
# broker that drops, duplicates, reorders, tampers and replays. Qt Core
# supplies the HMAC (chess_online itself has no crypto).
find_package(Qt6 QUIET COMPONENTS Core)
if(TARGET Qt6::Core)
    chess_test(online_tests online online/online_tests.cpp)
    target_link_libraries(online_tests PRIVATE chess_online Qt6::Core)
else()
    message(STATUS "Qt6 Core not found: skipping online_tests")
endif()

chess_test(search_tests search search/search_tests.cpp search/search_nnue_tests.cpp)
target_link_libraries(search_tests PRIVATE chess_own_engine)

chess_test(nnue_tests nnue nnue/nnue_tests.cpp)
target_link_libraries(nnue_tests PRIVATE chess_nnue)
target_compile_definitions(nnue_tests PRIVATE CHESS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

chess_test(nnue_train_tests nnue TIMEOUT 300 nnue/nnue_train_tests.cpp)
target_link_libraries(nnue_train_tests PRIVATE chess_nnue_train chess_search)

# The GPU tests skip themselves when there is no device.
if(TARGET chess_nnue_cuda)
    target_link_libraries(nnue_tests PRIVATE chess_nnue_cuda)
endif()
if(TARGET chess_nnue_train_cuda)
    target_link_libraries(nnue_train_tests PRIVATE chess_nnue_train_cuda)
endif()

# The screenshot reader: the board finder, the square classifier and its
# weights file. vision_render_tests draws its pictures with the training
# renderer (Qt Gui + Svg), so it is a program of its own; its held-out piece
# sets come from scripts/fetch-piece-sets.sh, or that test skips itself.
chess_test(vision_tests vision vision/vision_tests.cpp)
target_link_libraries(vision_tests PRIVATE chess_vision)
if(TARGET chess_vision_render)
    chess_test(vision_render_tests vision TIMEOUT 300 vision/vision_render_tests.cpp)
    target_link_libraries(vision_render_tests PRIVATE chess_vision_render Qt6::Gui)
endif()

# ui_tests: the Qt-side pieces that can be tested headless (the move list
# model, checked by QAbstractItemModelTester, QtExecutor and the board's
# promotion menu), on the offscreen platform plugin.
if(TARGET chess_ui)
    find_package(Qt6 QUIET COMPONENTS Test)
    if(TARGET Qt6::Test)
        add_executable(ui_tests ui/ui_tests.cpp)
        target_link_libraries(ui_tests PRIVATE chess_ui Qt6::Test GTest::gtest)
        if(WIN32 AND WINDEPLOYQT)
            add_custom_command(TARGET ui_tests POST_BUILD
                COMMAND "${WINDEPLOYQT}" --no-translations --no-system-d3d-compiler --no-opengl-sw "$<TARGET_FILE:ui_tests>"
                VERBATIM)
        endif()
        # PRE_TEST: list the tests when ctest runs, after the Qt DLLs are in place.
        gtest_discover_tests(ui_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 60 PROPERTIES LABELS ui)
    else()
        message(STATUS "Qt6 Test not found: skipping ui_tests")
    endif()
endif()

# The online game's transport against the real public MQTT broker (EMQX);
# each test skips itself when the broker can't be reached.
if(TARGET chess_net)
    chess_test(net_tests net TIMEOUT 90 net/net_tests.cpp)
    target_link_libraries(net_tests PRIVATE chess_net)
endif()

# Microbenchmarks (Google Benchmark, optional: skipped if it isn't installed).
add_subdirectory(bench)

cmake_minimum_required(VERSION 3.24)
project(ChessCpp VERSION 0.1 LANGUAGES CXX)

# Modern C++: C++23, no compiler-specific extensions.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# chess_core: the rules of chess. No UI, no engine, no dependencies.
# Everything else (console tools, the Qt app) builds on top of this.
# ---------------------------------------------------------------------------
add_library(chess_core
    src/core/types.cpp
    src/core/position.cpp
    src/core/notation.cpp
    src/core/game.cpp
    src/core/perft.cpp
)
target_include_directories(chess_core PUBLIC src)

if(MSVC)
    # /W4: high warning level, /permissive-: strict standard conformance,
    # /utf-8: source files are UTF-8
    target_compile_options(chess_core PUBLIC /W4 /permissive- /utf-8)
else()
    target_compile_options(chess_core PUBLIC -Wall -Wextra -Wpedantic)
endif()

# Console tool: count positions ("perft") and show them per first move.
add_executable(chess_perft apps/perft_cli.cpp)
target_link_libraries(chess_perft PRIVATE chess_core)

# Unit tests (tiny self-made test harness, no external framework).
enable_testing()
add_executable(chess_tests tests/core_tests.cpp)
target_link_libraries(chess_tests PRIVATE chess_core)
add_test(NAME chess_tests COMMAND chess_tests)

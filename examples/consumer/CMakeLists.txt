# A separate project that uses an *installed* chess_core, the way any
# other program would. Build it against an install prefix:
#
#   cmake --install build/local --config Release --prefix ../chess-install --component chess
#   cmake -S examples/consumer -B build/consumer -DCMAKE_PREFIX_PATH=../chess-install
#   cmake --build build/consumer --config Release
#
# Nothing here knows where ChessCpp's sources are: only the package.
cmake_minimum_required(VERSION 3.24)
project(chess_consumer LANGUAGES CXX)

find_package(chess 0.2 CONFIG REQUIRED)
message(STATUS "Found chess ${chess_VERSION} (shared: ${chess_SHARED}) in ${chess_DIR}")

add_executable(chess_consumer main.cpp)
# One line: include directories, the C++23 requirement, CHESS_CORE_STATIC
# (or the DLL import) all come with the target's usage requirements.
target_link_libraries(chess_consumer PRIVATE chess::core)

# Windows has no rpath: a DLL must sit next to the .exe (or on PATH).
# TARGET_RUNTIME_DLLS lists the DLLs the program needs. (Only for a shared
# chess::core: `cmake -E copy_if_different` fails when given no files.)
get_target_property(_chess_core_type chess::core TYPE)
if(WIN32 AND _chess_core_type STREQUAL "SHARED_LIBRARY")
    add_custom_command(TARGET chess_consumer POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different $<TARGET_RUNTIME_DLLS:chess_consumer>
                "$<TARGET_FILE_DIR:chess_consumer>"
        COMMAND_EXPAND_LISTS)
endif()

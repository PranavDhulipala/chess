# Microbenchmarks with Google Benchmark (track 2). Optional: if the library
# isn't installed (vcpkg: `benchmark`), the core still builds without them.
#
#   cmake --build --preset local --target chess_bench
#   build/local/Release/chess_bench.exe --benchmark_filter=Perft
#
# Always benchmark a Release build.

find_package(benchmark CONFIG QUIET)
if(NOT benchmark_FOUND)
    message(STATUS "Google Benchmark not found: skipping benchmarks/ (install it with vcpkg to enable)")
    return()
endif()

add_executable(chess_bench movegen_bench.cpp)
target_link_libraries(chess_bench PRIVATE chess_core benchmark::benchmark benchmark::benchmark_main)

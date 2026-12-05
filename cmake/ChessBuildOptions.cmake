# Build options that apply to the whole build (track 3): sanitizers,
# coverage and clang-tidy. Included from the top-level CMakeLists.txt
# *before* any target is created, so every target (and GoogleTest, if it is
# built from source) gets the same instrumentation.
#
#   -DCHESSCPP_SANITIZERS="address;undefined"   ASan + UBSan
#   -DCHESSCPP_SANITIZERS=thread                TSan (cannot be combined with ASan)
#   -DCHESSCPP_COVERAGE=ON                      gcov/llvm-cov counters (GCC/Clang)
#   -DCHESSCPP_CLANG_TIDY=ON                    run clang-tidy on every file as it compiles
#
# The presets linux-gcc-asan, linux-gcc-tsan, linux-gcc-coverage and
# linux-clang-tidy set these for you.

set(CHESSCPP_SANITIZERS "" CACHE STRING
    "Sanitizers for every target, e.g. 'address;undefined' or 'thread' (MSVC: 'address' only)")
option(CHESSCPP_COVERAGE "Instrument for coverage (GCC/Clang --coverage)" OFF)
option(CHESSCPP_CLANG_TIDY "Run clang-tidy while compiling (uses .clang-tidy)" OFF)

if(CHESSCPP_SANITIZERS)
    # BEGIN SOLUTION(track3): Turn CHESSCPP_SANITIZERS into compile and link flags (GCC/Clang: -fsanitize=..., MSVC: /fsanitize=address).
    if(MSVC)
        if(NOT CHESSCPP_SANITIZERS STREQUAL "address")
            message(FATAL_ERROR "MSVC supports only CHESSCPP_SANITIZERS=address, not '${CHESSCPP_SANITIZERS}'")
        endif()
        # ASan is incompatible with /RTC1 (the Debug default) and incremental linking.
        string(REPLACE "/RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
        add_compile_options(/fsanitize=address /Zi)
        add_link_options(/INCREMENTAL:NO /DEBUG)
    else()
        if("thread" IN_LIST CHESSCPP_SANITIZERS AND "address" IN_LIST CHESSCPP_SANITIZERS)
            message(FATAL_ERROR "ThreadSanitizer and AddressSanitizer cannot be used together")
        endif()
        list(JOIN CHESSCPP_SANITIZERS "," _chess_sanitizers)
        # -fno-omit-frame-pointer: readable stacks. -fno-sanitize-recover: UBSan
        # findings fail the test instead of just printing a line.
        add_compile_options(-fsanitize=${_chess_sanitizers} -fno-omit-frame-pointer
                            -fno-sanitize-recover=all -g)
        add_link_options(-fsanitize=${_chess_sanitizers})
    endif()
    message(STATUS "ChessCpp: sanitizers enabled: ${CHESSCPP_SANITIZERS}")
    # STUB message(WARNING "CHESSCPP_SANITIZERS is set, but sanitizer flags are not implemented yet (track 3)")
    # END SOLUTION
    # GCC's flow-based warnings see through sanitizer instrumentation badly:
    # -Wmaybe-uninitialized fires inside libstdc++'s <regex> (GCC docs:
    # "-fsanitize=... may cause false positives"). The normal build keeps it.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        add_compile_options(-Wno-maybe-uninitialized)
    endif()
endif()

if(CHESSCPP_COVERAGE)
    if(MSVC)
        message(FATAL_ERROR "CHESSCPP_COVERAGE needs GCC or Clang (on Windows use OpenCppCoverage instead)")
    endif()
    # -O0 so lines map 1:1 to code; --coverage = -fprofile-arcs -ftest-coverage.
    add_compile_options(--coverage -O0 -g)
    add_link_options(--coverage)
endif()

if(CHESSCPP_CLANG_TIDY)
    find_program(CHESSCPP_CLANG_TIDY_EXE NAMES clang-tidy-19 clang-tidy REQUIRED)
    # Header filter and checks come from .clang-tidy at the repository root.
    set(CMAKE_CXX_CLANG_TIDY "${CHESSCPP_CLANG_TIDY_EXE}")
endif()

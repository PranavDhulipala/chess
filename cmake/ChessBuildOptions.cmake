# Build options for the whole build, included before any target is created so
# every target (and GoogleTest, if built from source) gets the same flags.
#
#   -DCHESS_SANITIZERS="address;undefined"   ASan + UBSan
#   -DCHESS_SANITIZERS=thread                TSan (cannot be combined with ASan)
#   -DCHESS_COVERAGE=ON                      gcov/llvm-cov counters (GCC/Clang)
#   -DCHESS_CLANG_TIDY=ON                    run clang-tidy on every file as it compiles
#   -DCHESS_HARDEN=ON                        stack protector, FORTIFY, PIE, RELRO, CET / CFG
#
# The presets linux-gcc-asan, linux-gcc-tsan, linux-gcc-coverage and
# linux-clang-tidy set these for you.

set(CHESS_SANITIZERS "" CACHE STRING
    "Sanitizers for every target, e.g. 'address;undefined' or 'thread' (MSVC: 'address' only)")
option(CHESS_COVERAGE "Instrument for coverage (GCC/Clang --coverage)" OFF)
option(CHESS_CLANG_TIDY "Run clang-tidy while compiling (uses .clang-tidy)" OFF)
option(CHESS_HARDEN "Build with hardening flags (stack protector, FORTIFY_SOURCE, PIE, RELRO, CFG/CET)" OFF)

if(CHESS_SANITIZERS)
    if(MSVC)
        if(NOT CHESS_SANITIZERS STREQUAL "address")
            message(FATAL_ERROR "MSVC supports only CHESS_SANITIZERS=address, not '${CHESS_SANITIZERS}'")
        endif()
        # ASan is incompatible with /RTC1 (the Debug default) and incremental linking.
        string(REPLACE "/RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
        add_compile_options(/fsanitize=address /Zi)
        add_link_options(/INCREMENTAL:NO /DEBUG)
    else()
        if("thread" IN_LIST CHESS_SANITIZERS AND "address" IN_LIST CHESS_SANITIZERS)
            message(FATAL_ERROR "ThreadSanitizer and AddressSanitizer cannot be used together")
        endif()
        list(JOIN CHESS_SANITIZERS "," _chess_sanitizers)
        # -fno-omit-frame-pointer: readable stacks. -fno-sanitize-recover: UBSan
        # findings fail the test instead of just printing a line.
        add_compile_options(-fsanitize=${_chess_sanitizers} -fno-omit-frame-pointer
                            -fno-sanitize-recover=all -g)
        add_link_options(-fsanitize=${_chess_sanitizers})
    endif()
    message(STATUS "Chess: sanitizers enabled: ${CHESS_SANITIZERS}")
    # GCC's flow-based warnings see through sanitizer instrumentation badly:
    # -Wmaybe-uninitialized fires inside libstdc++'s <regex> (GCC docs:
    # "-fsanitize=... may cause false positives"). The normal build keeps it.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        add_compile_options(-Wno-maybe-uninitialized)
    endif()
endif()

if(CHESS_COVERAGE)
    if(MSVC)
        message(FATAL_ERROR "CHESS_COVERAGE needs GCC or Clang (on Windows use OpenCppCoverage instead)")
    endif()
    # -O0 so lines map 1:1 to code; --coverage = -fprofile-arcs -ftest-coverage.
    add_compile_options(--coverage -O0 -g)
    add_link_options(--coverage)
endif()

if(CHESS_CLANG_TIDY)
    find_program(CHESS_CLANG_TIDY_EXE NAMES clang-tidy-19 clang-tidy REQUIRED)
    # Header filter and checks come from .clang-tidy at the repository root.
    set(CMAKE_CXX_CLANG_TIDY "${CHESS_CLANG_TIDY_EXE}")
endif()

# Hardening:
#   GCC / Clang
#     -fstack-protector-strong   canary before the return address of functions with arrays/addresses taken
#     -fstack-clash-protection   probe each page of big stack allocations (no jumping over the guard page)
#     -D_FORTIFY_SOURCE=3        memcpy/strcpy/read/... checked against the object size the compiler knows
#                                (needs optimisation, so not in Debug; 3 = also dynamic sizes, GCC 12+)
#     -D_GLIBCXX_ASSERTIONS      bounds checks in std::vector::operator[], std::span, ... (cheap)
#     PIE (-fPIE -pie)           the executable is relocatable: ASLR applies to it too
#     -z relro -z now            relocations resolved at start-up, then the GOT is made read-only
#     -z noexecstack             no executable stack
#     -fcf-protection=full       x86 CET: IBT (endbr64 landing pads) + shadow-stack compatibility
#     -mbranch-protection=standard   the AArch64 equivalent (PAC + BTI)
#   MSVC
#     /GS                        stack cookies (on by default; made explicit)
#     /guard:cf                  Control Flow Guard: indirect calls checked against a bitmap of valid targets
#     /DYNAMICBASE /HIGHENTROPYVA  ASLR with 64-bit entropy
#     /NXCOMPAT                  DEP
#     /CETCOMPAT                 compatible with the CET shadow stack
if(CHESS_HARDEN)
    if(MSVC)
        add_compile_options(/GS /guard:cf)
        add_link_options(/guard:cf /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT)
    else()
        include(CheckPIESupported)
        check_pie_supported(LANGUAGES CXX)
        set(CMAKE_POSITION_INDEPENDENT_CODE ON)

        add_compile_options(-fstack-protector-strong -fstack-clash-protection -D_GLIBCXX_ASSERTIONS)
        # Ubuntu's GCC already defines _FORTIFY_SOURCE: undefine first to set our level without a warning.
        add_compile_options("$<$<NOT:$<CONFIG:Debug>>:-U_FORTIFY_SOURCE;-D_FORTIFY_SOURCE=3>")

        if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
            add_compile_options(-fcf-protection=full)
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
            add_compile_options(-mbranch-protection=standard)
        endif()
        if(NOT APPLE)
            add_link_options(-Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
        endif()
    endif()
    message(STATUS "CHESS_HARDEN: hardening flags on")
endif()

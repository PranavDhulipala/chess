# Build options that apply to the whole build (track 3): sanitizers,
# coverage and clang-tidy. Included from the top-level CMakeLists.txt
# *before* any target is created, so every target (and GoogleTest, if it is
# built from source) gets the same instrumentation.
#
#   -DCHESSCPP_SANITIZERS="address;undefined"   ASan + UBSan
#   -DCHESSCPP_SANITIZERS=thread                TSan (cannot be combined with ASan)
#   -DCHESSCPP_COVERAGE=ON                      gcov/llvm-cov counters (GCC/Clang)
#   -DCHESSCPP_CLANG_TIDY=ON                    run clang-tidy on every file as it compiles
#   -DCHESSCPP_FUZZ=ON                          libFuzzer coverage instrumentation (Clang)
#   -DCHESSCPP_HARDEN=ON                        stack protector, FORTIFY, PIE, RELRO, CET / CFG (track 11)
#   -DCHESSCPP_REPRODUCIBLE=ON                  no build paths or timestamps in the output (track 11)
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

# ---- Fuzzing (track 3's chess_fuzz, track 11's targets: fuzz/CMakeLists.txt) ----
option(CHESSCPP_FUZZ "Build the libFuzzer targets (needs Clang; preset linux-clang-fuzz)" OFF)
if(CHESSCPP_FUZZ AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
    # Coverage feedback for *all* our code, not just each fuzz target's own
    # file: libFuzzer can only steer towards paths it can see. ASan/UBSan come
    # from CHESSCPP_SANITIZERS above.
    add_compile_options(-fsanitize=fuzzer-no-link)
endif()

# ---- Hardening (track 11) ----------------------------------------------------
#
#   cmake --preset linux-gcc -DCHESSCPP_HARDEN=ON     then tools/check-hardening.sh
#
# What each flag buys (see course/track11.md):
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

option(CHESSCPP_HARDEN "Build with hardening flags (stack protector, FORTIFY_SOURCE, PIE, RELRO, CFG/CET)" OFF)

if(CHESSCPP_HARDEN)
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
    message(STATUS "CHESSCPP_HARDEN: hardening flags on")
endif()

# ---- Reproducible builds (track 11) -------------------------------------------
# The same commit, built twice (in different
# directories, at different times), gives byte-identical binaries and .deb.
#
#   tools/check-reproducible.sh      builds twice and compares
#
# Sources of non-determinism, and what removes them:
#   absolute paths in __FILE__, assert messages and debug info
#                         -ffile-prefix-map=<dir>=.  (here)
#   timestamps (__DATE__, archive members, .deb file times)
#                         SOURCE_DATE_EPOCH (the scripts set it from the commit
#                         time; GCC uses it for __DATE__/__TIME__, CPack/dpkg for
#                         file times), and "ar D" (zero times/uids in .a files)
#   the build id          derived from the content (--build-id=sha1), so it is
#                         stable once everything else is
#   file order, locale, umask    the scripts fix them (LC_ALL=C, umask 022)
#   the git hash in version.hpp  same commit = same hash (a dirty tree is marked)
#
# MSVC: /Brepro makes the PE timestamp a content hash. PDB paths still embed
# the build directory; Windows artifacts are not checked byte-for-byte.

option(CHESSCPP_REPRODUCIBLE "Strip build paths and timestamps from the binaries (reproducible builds)" OFF)

if(CHESSCPP_REPRODUCIBLE)
    if(MSVC)
        add_compile_options(/Brepro)
        add_link_options(/Brepro)
    else()
        # Most specific last: GCC uses the last -ffile-prefix-map that matches,
        # and the build directory may be inside the source directory.
        add_compile_options(
            "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=."
            "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build")
        add_link_options(-Wl,--build-id=sha1)
        foreach(lang C CXX)
            set(CMAKE_${lang}_ARCHIVE_CREATE "<CMAKE_AR> qcD <TARGET> <LINK_FLAGS> <OBJECTS>")
            set(CMAKE_${lang}_ARCHIVE_APPEND "<CMAKE_AR> qD <TARGET> <LINK_FLAGS> <OBJECTS>")
            set(CMAKE_${lang}_ARCHIVE_FINISH "<CMAKE_RANLIB> -D <TARGET>")
        endforeach()
    endif()
    if(DEFINED ENV{SOURCE_DATE_EPOCH})
        message(STATUS "CHESSCPP_REPRODUCIBLE: SOURCE_DATE_EPOCH=$ENV{SOURCE_DATE_EPOCH}")
    else()
        message(STATUS "CHESSCPP_REPRODUCIBLE: set SOURCE_DATE_EPOCH (e.g. git log -1 --format=%ct) for fixed timestamps")
    endif()
endif()

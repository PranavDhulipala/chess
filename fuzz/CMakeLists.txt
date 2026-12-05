# Fuzzing (track 3).
#
# chess_fuzz_replay  every compiler: replays fuzz/corpus as a CTest test.
# chess_fuzz         Clang + -DCHESSCPP_FUZZ=ON only: the real libFuzzer
#                    binary (preset linux-clang-fuzz). Run it by hand:
#                      mkdir -p /tmp/corpus && build/linux-clang-fuzz/fuzz/chess_fuzz /tmp/corpus fuzz/corpus/*/
#                    New crashes appear as crash-<hash> files: minimise with
#                    -minimize_crash=1, fix the bug, and add the file to
#                    fuzz/corpus/regressions/ so it is replayed forever.

add_executable(chess_fuzz_replay fen_uci_fuzzer.cpp replay_main.cpp)
target_link_libraries(chess_fuzz_replay PRIVATE chess_engine)
add_test(NAME fuzz.replay_corpus COMMAND chess_fuzz_replay "${CMAKE_CURRENT_SOURCE_DIR}/corpus")
set_tests_properties(fuzz.replay_corpus PROPERTIES LABELS "track3;fuzz" TIMEOUT 60)

# Track 11: one target per input format, each built one of two ways:
#   CHESSCPP_FUZZ=ON (Clang): linked with libFuzzer. With the linux-clang-fuzz preset:
#       cmake --build --preset linux-clang-fuzz --target fuzz_fen
#       mkdir -p /tmp/fen && build/linux-clang-fuzz/fuzz/fuzz_fen /tmp/fen fuzz/corpus/fen -max_total_time=60
#   otherwise (MSVC, GCC): linked with replay_main.cpp, and CTest replays the
#   seed corpus (label track11), so the targets always build and every input
#   a fuzzer once crashed on, saved into the corpus, stays fixed.
# The daemon protocol target is added from the top-level CMakeLists.txt,
# after src/daemon (Linux only).

# chess_fuzz_target(<name> <source> <corpus dir> [libraries...])
function(chess_fuzz_target name source corpus)
    set(_corpus "${PROJECT_SOURCE_DIR}/${corpus}")
    if(CHESSCPP_FUZZ AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
        add_executable(${name} "${PROJECT_SOURCE_DIR}/${source}")
        target_link_options(${name} PRIVATE -fsanitize=fuzzer)
        # libFuzzer treats directory arguments as corpora it may add to, so
        # replay the seeds as single files (it runs each once, then exits).
        file(GLOB _seeds CONFIGURE_DEPENDS "${_corpus}/*")
        add_test(NAME ${name}.seeds COMMAND ${name} ${_seeds})
    else()
        add_executable(${name} "${PROJECT_SOURCE_DIR}/${source}" "${PROJECT_SOURCE_DIR}/fuzz/replay_main.cpp")
        add_test(NAME ${name}.seeds COMMAND ${name} "${_corpus}")
    endif()
    target_include_directories(${name} PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(${name} PRIVATE chess_core chess_security ${ARGN})
    set_tests_properties(${name}.seeds PROPERTIES LABELS "track11;fuzz" TIMEOUT 60)
endfunction()

chess_fuzz_target(fuzz_fen fuzz/fuzz_fen.cpp fuzz/corpus/fen)
chess_fuzz_target(fuzz_pgn fuzz/fuzz_pgn.cpp fuzz/corpus/pgn)

# Track 11 lab: a decoder with a planted oversized-length bug. Built, never
# run as a test: the point is to find the bug with the fuzzer (docs/labs/track11.md).
set(_lab ${PROJECT_SOURCE_DIR}/labs/track11)
if(CHESSCPP_FUZZ AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
    add_executable(lab_fuzz_framed_decoder ${_lab}/fuzz_framed_decoder.cpp ${_lab}/framed_decoder.cpp)
    target_link_options(lab_fuzz_framed_decoder PRIVATE -fsanitize=fuzzer)
else()
    add_executable(lab_fuzz_framed_decoder ${_lab}/fuzz_framed_decoder.cpp ${_lab}/framed_decoder.cpp replay_main.cpp)
endif()
# chess_security: the fix uses ByteReader.
target_link_libraries(lab_fuzz_framed_decoder PRIVATE chess_security chess_warnings)

# CHESSCPP_FUZZ is declared in cmake/ChessBuildOptions.cmake.
if(CHESSCPP_FUZZ)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR MSVC)
        message(WARNING "CHESSCPP_FUZZ needs Clang with libFuzzer: skipping chess_fuzz")
        return()
    endif()
    add_executable(chess_fuzz fen_uci_fuzzer.cpp)
    target_link_libraries(chess_fuzz PRIVATE chess_engine)
    # -fsanitize=fuzzer links libFuzzer's main(); add ASan/UBSan through
    # CHESSCPP_SANITIZERS so the whole program is instrumented the same way.
    target_compile_options(chess_fuzz PRIVATE -fsanitize=fuzzer)
    target_link_options(chess_fuzz PRIVATE -fsanitize=fuzzer)

    # A short smoke run on every CI build: 30 seconds from the seed corpus.
    # New inputs go to a scratch folder in the build tree, never the sources.
    add_test(NAME fuzz.smoke
        COMMAND chess_fuzz -max_total_time=30 -timeout=5 -rss_limit_mb=2048
                "${CMAKE_CURRENT_BINARY_DIR}/corpus-work" "${CMAKE_CURRENT_SOURCE_DIR}/corpus")
    set_tests_properties(fuzz.smoke PROPERTIES LABELS "track3;fuzz" TIMEOUT 120)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/corpus-work")
endif()

# Fuzz targets (track 3 set up fuzzing and the chess_fuzz target in
# fuzz/CMakeLists.txt; track 11 adds more targets with this helper).
#
# Every fuzz target is a file with LLVMFuzzerTestOneInput(data, size). It is
# built one of two ways:
#
#   CHESSCPP_FUZZ=ON (Clang): linked with libFuzzer. Use the
#   linux-clang-fuzz preset, which also sets CHESSCPP_SANITIZERS to
#   "address;undefined" so that memory errors crash instead of passing silently:
#       cmake --preset linux-clang-fuzz && cmake --build --preset linux-clang-fuzz --target fuzz_fen
#       mkdir -p /tmp/fen && build/linux-clang-fuzz/fuzz/fuzz_fen /tmp/fen fuzz/corpus/fen -max_total_time=60
#
#   otherwise (MSVC, GCC, any build): linked with fuzz/replay_main.cpp, a
#   plain main() that runs the target once per corpus file. CTest runs that on
#   the seed corpus (label track11), so the targets always build and every
#   crash a fuzzer once found, saved into the corpus, stays fixed.

option(CHESSCPP_FUZZ "Build the libFuzzer targets (needs Clang)" OFF)

if(CHESSCPP_FUZZ AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
    # Coverage feedback for *all* our code, not just the fuzz target's own
    # file: libFuzzer can only steer towards new paths it can see.
    add_compile_options(-fsanitize=fuzzer-no-link)
endif()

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

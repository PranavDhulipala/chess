# Track 11: fuzz targets.
#
# Every fuzz target is a file with LLVMFuzzerTestOneInput(data, size). It is
# built one of two ways:
#
#   CHESSCPP_FUZZ=ON (clang, Linux): linked with libFuzzer, ASan and UBSan.
#   Everything is compiled with coverage instrumentation, so use a separate
#   build directory:
#       cmake -B build/fuzz -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang \
#             -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCHESSCPP_FUZZ=ON -DCHESSCPP_BUILD_APP=OFF
#       cmake --build build/fuzz --target fuzz_fen
#       mkdir -p /tmp/fen && build/fuzz/fuzz/fuzz_fen /tmp/fen fuzz/corpus/fen -max_total_time=60
#
#   otherwise (MSVC, GCC, any build): linked with fuzz/replay_main.cpp, a
#   plain main() that runs the target once per corpus file. CTest runs that on
#   the seed corpus (label track11), so the targets always build and every
#   crash a fuzzer once found, saved into the corpus, stays fixed.

option(CHESSCPP_FUZZ "Build fuzz targets with libFuzzer + ASan + UBSan (clang only; use a separate build dir)" OFF)

if(CHESSCPP_FUZZ)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "CHESSCPP_FUZZ needs clang (libFuzzer): -DCMAKE_CXX_COMPILER=clang++")
    endif()
    add_compile_options(-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

# chess_fuzz_target(<name> <source> <corpus dir> [libraries...])
function(chess_fuzz_target name source corpus)
    set(_corpus "${PROJECT_SOURCE_DIR}/${corpus}")
    if(CHESSCPP_FUZZ)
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
    set_tests_properties(${name}.seeds PROPERTIES LABELS track11)
endfunction()

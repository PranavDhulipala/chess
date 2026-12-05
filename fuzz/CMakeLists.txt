# Track 11: fuzz targets (see cmake/fuzzing.cmake for the two ways they build).
# The daemon protocol target is added from the top-level CMakeLists.txt,
# after src/daemon (Linux only).

chess_fuzz_target(fuzz_fen fuzz/fuzz_fen.cpp fuzz/corpus/fen)
chess_fuzz_target(fuzz_pgn fuzz/fuzz_pgn.cpp fuzz/corpus/pgn)

# Lab 1: a decoder with a planted oversized-length bug. Built, never run as a
# test: the point is to find the bug with the fuzzer (docs/labs/track11.md).
set(_lab ${PROJECT_SOURCE_DIR}/labs/track11)
if(CHESSCPP_FUZZ)
    add_executable(lab_fuzz_framed_decoder ${_lab}/fuzz_framed_decoder.cpp ${_lab}/framed_decoder.cpp)
    target_link_options(lab_fuzz_framed_decoder PRIVATE -fsanitize=fuzzer)
else()
    add_executable(lab_fuzz_framed_decoder ${_lab}/fuzz_framed_decoder.cpp ${_lab}/framed_decoder.cpp replay_main.cpp)
endif()
target_link_libraries(lab_fuzz_framed_decoder PRIVATE chess_warnings)

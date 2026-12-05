# Track 9: our own engine.
#
# chess_search: search, evaluation, transposition table, time management and
# the UCI server. Depends on chess_core and chess_nnue (track 10, itself
# core-only): no engine client, no Qt. See nnue_evaluator.hpp for why.
add_library(chess_search
    evaluator.cpp
    variant_eval.cpp
    nnue_evaluator.cpp
    tt.cpp
    time_manager.cpp
    search.cpp
    uci_server.cpp
)
target_link_libraries(chess_search PUBLIC chess_core chess_nnue Threads::Threads)
# The last place the bundled network is looked for: the source tree (so every
# program in the build tree finds data/nnue/chesscpp-768.nnue).
target_compile_definitions(chess_search PRIVATE CHESSCPP_DATA_DIR="${PROJECT_SOURCE_DIR}/data")

# chess_own_engine: the search behind the app's IEngine interface (in-process).
add_library(chess_own_engine own_engine.cpp)
target_link_libraries(chess_own_engine PUBLIC chess_search chess_engine)

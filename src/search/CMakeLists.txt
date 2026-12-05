# Track 9: our own engine.
#
# chess_search: search, evaluation, transposition table, time management and
# the UCI server. Depends on chess_core only (no engine client, no Qt).
add_library(chess_search
    evaluator.cpp
    variant_eval.cpp
    tt.cpp
    time_manager.cpp
    search.cpp
    uci_server.cpp
)
target_link_libraries(chess_search PUBLIC chess_core Threads::Threads)

# chess_own_engine: the search behind the app's IEngine interface (in-process).
add_library(chess_own_engine own_engine.cpp)
target_link_libraries(chess_own_engine PUBLIC chess_search chess_engine)

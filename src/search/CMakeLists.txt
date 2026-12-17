# Our own engine.
#
# chess_search: search, evaluation, transposition table and time management.
# Depends on chess_core and chess_nnue (itself core-only): no engine client, no Qt.
add_library(chess_search
    evaluator.cpp
    nnue_evaluator.cpp
    tt.cpp
    search.cpp
)
target_link_libraries(chess_search PUBLIC chess_core chess_nnue Threads::Threads)
# The last place the bundled network is looked for: the source tree (so every
# program in the build tree finds src/search/chess-768.nnue).
# The browser build has no source tree: the network is embedded at /nnue (src/ui).
if(CHESS_WEB)
    target_compile_definitions(chess_search PRIVATE CHESS_NETWORK_DIR="/nnue")
else()
    target_compile_definitions(chess_search PRIVATE CHESS_NETWORK_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# chess_own_engine: the search behind the app's IEngine interface (in-process).
add_library(chess_own_engine own_engine.cpp)
target_link_libraries(chess_own_engine PUBLIC chess_search chess_engine)

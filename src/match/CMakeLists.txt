# Track 9: engine-vs-engine matches (any IEngine), Elo and SPRT statistics.
add_library(chess_match_lib
    sprt.cpp
    match.cpp
)
target_link_libraries(chess_match_lib PUBLIC chess_engine)

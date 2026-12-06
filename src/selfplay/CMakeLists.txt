# Track 10D: self-play training data for the NNUE (chess_selfplay library and tool).
add_library(chess_selfplay_lib selfplay.cpp)
target_link_libraries(chess_selfplay_lib PUBLIC chess_search)
target_include_directories(chess_selfplay_lib PUBLIC "${PROJECT_SOURCE_DIR}/src")

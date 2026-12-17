# Screenshot to position. chess_vision is Qt-free: the board finder, the square
# classifier (built from the NNUE trainer's dense layers and RNG) and the
# weights file. The UI hands it pictures as plain RGB buffers.
add_library(chess_vision
    board_finder.cpp
    square_net.cpp
    recognize.cpp
)
# The trainer pieces it reuses (dense layers, RNG, little-endian I/O) are headers.
target_link_libraries(chess_vision PUBLIC chess_core)
# The last place the trained weights are looked for: the source tree.
if(CHESS_WEB)
    # The browser build embeds the weights at /vision (src/ui/CMakeLists.txt).
    target_compile_definitions(chess_vision PRIVATE CHESS_VISION_DIR="/vision")
    return()  # no training tools in the browser
endif()
target_compile_definitions(chess_vision PRIVATE CHESS_VISION_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

# Training data: synthetic boards and screenshots drawn with Qt (Gui + Svg),
# for vision_train and the tests only; the app never links it.
find_package(Qt6 6.4 QUIET COMPONENTS Gui Svg)
if(TARGET Qt6::Svg)
    add_library(chess_vision_render STATIC render.cpp)
    target_link_libraries(chess_vision_render PUBLIC chess_vision PRIVATE Qt6::Gui Qt6::Svg)
    add_executable(vision_train vision_train.cpp)
    target_link_libraries(vision_train PRIVATE chess_vision_render chess_nnue_train Qt6::Gui)
else()
    message(STATUS "Qt6 Svg not found: skipping vision_train")
endif()

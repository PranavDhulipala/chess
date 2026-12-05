# The Qt 6 desktop app. Only the files in this folder know about Qt.

qt_standard_project_setup()  # AUTOMOC etc.

qt_add_executable(chesscpp
    main.cpp
    main_window.cpp main_window.hpp
    board_widget.cpp board_widget.hpp
    eval_bar.cpp eval_bar.hpp
    lesson_loader.cpp lesson_loader.hpp
)
qt_add_resources(chesscpp "data"
    PREFIX "/"
    BASE "${PROJECT_SOURCE_DIR}"
    FILES "${PROJECT_SOURCE_DIR}/data/lessons.json"
)
target_link_libraries(chesscpp PRIVATE chess_app Qt6::Widgets)
set_target_properties(chesscpp PROPERTIES
    WIN32_EXECUTABLE ON      # no console window on Windows
    OUTPUT_NAME "ChessCpp"
)

# Optional: put a copy of Stockfish next to the app, in engine/.
if(CHESSCPP_STOCKFISH)
    if(WIN32)
        set(_engine_name "stockfish.exe")
    else()
        set(_engine_name "stockfish")
    endif()
    add_custom_command(TARGET chesscpp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:chesscpp>/engine"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CHESSCPP_STOCKFISH}" "$<TARGET_FILE_DIR:chesscpp>/engine/${_engine_name}"
        VERBATIM)
endif()

# On Windows, copy the Qt DLLs next to the exe so it runs from the build folder.
if(WIN32)
    find_program(WINDEPLOYQT windeployqt HINTS "${Qt6_DIR}/../../../bin")
    if(WINDEPLOYQT)
        add_custom_command(TARGET chesscpp POST_BUILD
            COMMAND "${WINDEPLOYQT}" --no-translations --no-system-d3d-compiler --no-opengl-sw
                    "$<TARGET_FILE:chesscpp>"
            COMMENT "Copying Qt DLLs next to ChessCpp.exe"
            VERBATIM)
    endif()
endif()

install(TARGETS chesscpp RUNTIME DESTINATION bin BUNDLE DESTINATION .)

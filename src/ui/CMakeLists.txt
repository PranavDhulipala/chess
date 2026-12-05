# The Qt 6 desktop app. Only the files in this folder know about Qt.

qt_standard_project_setup()  # AUTOMOC etc.

# chess_ui: the widgets and models, as a library so tests can link them.
qt_add_library(chess_ui STATIC
    main_window.cpp main_window.hpp
    board_widget.cpp board_widget.hpp
    eval_bar.cpp eval_bar.hpp
    lesson_loader.cpp lesson_loader.hpp
    move_list_model.cpp move_list_model.hpp
    move_list_view.hpp
    new_game_dialog.cpp new_game_dialog.hpp
    player_bar.cpp player_bar.hpp
    practice_panel.cpp practice_panel.hpp
    qt_executor.hpp
    qt_settings_store.hpp
    style.hpp
)
target_link_libraries(chess_ui PUBLIC chess_app chess_own_engine Qt6::Widgets)
# Optional parts: each only if its library was built (graceful degradation).
if(TARGET chess_app_games)  # SQLite: the Games tab, autosave, the coach's analysis cache
    target_sources(chess_ui PRIVATE games_panel.cpp games_panel.hpp)
    target_link_libraries(chess_ui PUBLIC chess_app_games)
    target_compile_definitions(chess_ui PUBLIC CHESSCPP_HAS_GAMES_DB=1)
else()
    message(STATUS "chess_app_games not built: the app has no Games tab")
endif()
if(TARGET chess_app_online)  # chess_net: Play online
    target_sources(chess_ui PRIVATE online_dialog.cpp online_dialog.hpp)
    target_link_libraries(chess_ui PUBLIC chess_app_online)
    target_compile_definitions(chess_ui PUBLIC CHESSCPP_HAS_ONLINE=1)
else()
    message(STATUS "chess_app_online not built: the app has no online play")
endif()

qt_add_executable(chesscpp
    main.cpp
)
qt_add_resources(chesscpp "data"
    PREFIX "/"
    BASE "${PROJECT_SOURCE_DIR}"
    FILES "${PROJECT_SOURCE_DIR}/data/lessons.json" "${PROJECT_SOURCE_DIR}/data/scenarios.json"
)
target_link_libraries(chesscpp PRIVATE chess_ui chess_own_engine)  # own engine: --opponent own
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

# The bundled NNUE network (track 10), next to the app in nnue/, where the
# engine looks first (search::network_candidates). Installed to share/chesscpp/nnue.
set(_network "${PROJECT_SOURCE_DIR}/data/nnue/chesscpp-768.nnue")
add_custom_command(TARGET chesscpp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:chesscpp>/nnue"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_network}" "$<TARGET_FILE_DIR:chesscpp>/nnue/"
    VERBATIM)
install(FILES "${_network}" DESTINATION share/chesscpp/nnue)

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

# ui_tests (track 7): the Qt-side pieces that can be tested without a window:
# the move list model (checked by QAbstractItemModelTester) and QtExecutor.
# They need only QCoreApplication, so no display or platform plugin.
find_package(Qt6 QUIET COMPONENTS Test)
if(TARGET Qt6::Test)
    add_executable(ui_tests ${PROJECT_SOURCE_DIR}/tests/ui_tests.cpp)
    target_link_libraries(ui_tests PRIVATE chess_ui Qt6::Test GTest::gtest)
    if(WIN32 AND WINDEPLOYQT)
        add_custom_command(TARGET ui_tests POST_BUILD
            COMMAND "${WINDEPLOYQT}" --no-translations --no-system-d3d-compiler --no-opengl-sw "$<TARGET_FILE:ui_tests>"
            VERBATIM)
    endif()
    # PRE_TEST: list the tests when ctest runs, after the Qt DLLs are in place.
    gtest_discover_tests(ui_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 60 PROPERTIES LABELS track7)
else()
    message(STATUS "Qt6 Test not found: skipping ui_tests")
endif()

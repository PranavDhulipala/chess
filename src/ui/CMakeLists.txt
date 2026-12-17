# The Qt 6 desktop app. Only the files in this folder know about Qt.

qt_standard_project_setup()  # AUTOMOC etc.

# The headers are in include/ui/. They are listed with the sources so that
# AUTOMOC finds the Q_OBJECT classes in them and runs moc.
set(_ui "${PROJECT_SOURCE_DIR}/include/ui")

# chess_ui: the widgets and models, as a library so tests can link them.
qt_add_library(chess_ui STATIC
    main_window.cpp ${_ui}/main_window.hpp
    board_widget.cpp ${_ui}/board_widget.hpp
    eval_bar.cpp ${_ui}/eval_bar.hpp
    move_list_model.cpp ${_ui}/move_list_model.hpp
    ${_ui}/move_list_view.hpp
    move_ranking.cpp ${_ui}/move_ranking.hpp
    new_game_dialog.cpp ${_ui}/new_game_dialog.hpp
    online_dialog.cpp ${_ui}/online_dialog.hpp
    online_game.cpp ${_ui}/online_game.hpp
    plan_panel.cpp ${_ui}/plan_panel.hpp
    review_panel.cpp ${_ui}/review_panel.hpp
    play_panel.cpp ${_ui}/play_panel.hpp
    position_editor.cpp ${_ui}/position_editor.hpp
    script_runner.cpp ${_ui}/script_runner.hpp
    ${_ui}/qt_executor.hpp
    ${_ui}/qt_settings_store.hpp
    ${_ui}/style.hpp
    ${_ui}/ollama_model.hpp
    ${_ui}/voice_input.hpp
)
target_link_libraries(chess_ui PUBLIC chess_app chess_llm chess_online chess_net chess_own_engine chess_vision Qt6::Widgets Qt6::Network)
if(CHESS_WEB)
    # The browser has no Ollama server and can't record with child
    # processes: stand-ins, and the Plan box hides strategies in words.
    target_sources(chess_ui PRIVATE web_stubs.cpp)
    target_compile_definitions(chess_ui PUBLIC CHESS_WEB=1)
    set(_main main_web.cpp)  # no Stockfish, no command-line flags
else()
    # Strategies in words (src/llm): a local language model through Ollama,
    # and speech through whisper.cpp.
    target_sources(chess_ui PRIVATE ollama_model.cpp voice_input.cpp)
    set(_main main.cpp)
endif()

qt_add_executable(chess
    ${_main}
)
target_link_libraries(chess PRIVATE chess_ui chess_own_engine)  # own engine: --opponent own
set_target_properties(chess PROPERTIES
    WIN32_EXECUTABLE ON      # no console window on Windows
    OUTPUT_NAME "Chess"
)

set(_network "${PROJECT_SOURCE_DIR}/src/search/chess-768.nnue")

if(CHESS_WEB)
    # The browser build: the NNUE network inside the .wasm, at /nnue in its
    # virtual file system (CHESS_NETWORK_DIR in src/search). No Stockfish
    # and nothing to install. The page (web/) goes next to the .js and .wasm,
    # so the build folder is the whole site.
    target_link_options(chess PRIVATE "SHELL:--embed-file ${_network}@/nnue/chess-768.nnue")
    # Qt reserves 4 GB of shared memory up front by default; phones (Safari
    # on iOS above all) sometimes can't, and the page dies with "Out of
    # memory". The app uses about 100 MB.
    set_target_properties(chess PROPERTIES QT_WASM_MAXIMUM_MEMORY "512MB")
    target_link_options(chess PRIVATE
        "SHELL:--embed-file ${PROJECT_SOURCE_DIR}/src/vision/chess-squares.cvsn@/vision/chess-squares.cvsn")
    add_custom_command(TARGET chess POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PROJECT_SOURCE_DIR}/web/index.html"
                "${PROJECT_SOURCE_DIR}/web/coi-serviceworker.js" "$<TARGET_FILE_DIR:chess>"
        VERBATIM)
    return()
endif()

# Optional: put a copy of Stockfish next to the app, in engine/.
if(CHESS_STOCKFISH)
    if(WIN32)
        set(_engine_name "stockfish.exe")
    else()
        set(_engine_name "stockfish")
    endif()
    add_custom_command(TARGET chess POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:chess>/engine"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CHESS_STOCKFISH}" "$<TARGET_FILE_DIR:chess>/engine/${_engine_name}"
        VERBATIM)
endif()

# The bundled NNUE network (_network), next to the app in nnue/, where the
# engine looks first (search::network_candidates). Installed to share/chess/nnue.
add_custom_command(TARGET chess POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:chess>/nnue"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_network}" "$<TARGET_FILE_DIR:chess>/nnue/"
    VERBATIM)
install(FILES "${_network}" DESTINATION share/chess/nnue)

# The screenshot reader's square classifier, next to the app in vision/
# (vision::find_weights). Installed to share/chess/vision.
set(_squares "${PROJECT_SOURCE_DIR}/src/vision/chess-squares.cvsn")
add_custom_command(TARGET chess POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:chess>/vision"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_squares}" "$<TARGET_FILE_DIR:chess>/vision/"
    VERBATIM)
install(FILES "${_squares}" DESTINATION share/chess/vision)

# On Windows, copy the Qt DLLs next to the exe so it runs from the build folder.
if(WIN32)
    find_program(WINDEPLOYQT windeployqt HINTS "${Qt6_DIR}/../../../bin")
    if(WINDEPLOYQT)
        add_custom_command(TARGET chess POST_BUILD
            COMMAND "${WINDEPLOYQT}" --no-translations --no-system-d3d-compiler --no-opengl-sw
                    "$<TARGET_FILE:chess>"
            COMMENT "Copying Qt DLLs next to Chess.exe"
            VERBATIM)
    endif()
endif()

install(TARGETS chess RUNTIME DESTINATION bin BUNDLE DESTINATION .)

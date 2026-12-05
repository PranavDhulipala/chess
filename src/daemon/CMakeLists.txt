# Track 6: Linux systems programming. chess_analyzerd (epoll, signalfd,
# timerfd, eventfd, pidfd, socket activation), dlopen plugins with a C ABI,
# an mmap'ed opening book, the client CLI, tests and the .deb package.
# Linux only: the top-level CMakeLists.txt adds this directory on Linux.

enable_language(C)  # the sample plugins are plain C, to prove the ABI is C
include(GNUInstallDirs)

# The build tree mirrors the install tree (bin/, lib/chesscpp/plugins,
# share/chesscpp), so the daemon finds its plugins and book relative to its
# own executable in both: no absolute paths compiled in.
set(CHESSCPP_PLUGIN_SUBDIR "${CMAKE_INSTALL_LIBDIR}/chesscpp/plugins")
set(CHESSCPP_DATA_SUBDIR "${CMAKE_INSTALL_DATADIR}/chesscpp")
set(_stage "${CMAKE_BINARY_DIR}/stage")
set(_plugin_out "${_stage}/${CHESSCPP_PLUGIN_SUBDIR}")
set(_book "${_stage}/${CHESSCPP_DATA_SUBDIR}/book.bin")

add_library(chess_daemon STATIC
    log.cpp
    event_loop.cpp
    protocol.cpp
    opening_book.cpp
    plugin_host.cpp
    plugin_engine.cpp
    systemd.cpp
    subprocess.cpp
    proc.cpp
    server.cpp
    supervisor.cpp
)
target_include_directories(chess_daemon PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(chess_daemon PUBLIC chess_engine ${CMAKE_DL_LIBS})

add_executable(chess_analyzerd ${PROJECT_SOURCE_DIR}/apps/analyzerd_main.cpp)
target_link_libraries(chess_analyzerd PRIVATE chess_daemon)
target_compile_definitions(chess_analyzerd PRIVATE
    CHESSCPP_PLUGIN_SUBDIR="${CHESSCPP_PLUGIN_SUBDIR}"
    CHESSCPP_DATA_SUBDIR="${CHESSCPP_DATA_SUBDIR}")

add_executable(chess_analyze ${PROJECT_SOURCE_DIR}/apps/analyze_cli.cpp)
target_link_libraries(chess_analyze PRIVATE chess_daemon)

add_executable(chess_book_build ${PROJECT_SOURCE_DIR}/apps/book_build.cpp)
target_link_libraries(chess_book_build PRIVATE chess_daemon)

set_target_properties(chess_analyzerd chess_analyze chess_book_build PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${_stage}/bin")

# ---- plugins: MODULE libraries (dlopen-only, never linked against) --------
function(chess_plugin target name source out_dir)
    add_library(${target} MODULE ${source})
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(${target} PRIVATE chess_warnings)
    set_target_properties(${target} PROPERTIES
        PREFIX "" OUTPUT_NAME ${name}
        C_STANDARD 11 C_STANDARD_REQUIRED ON
        C_VISIBILITY_PRESET hidden            # export only CHESS_PLUGIN_EXPORT symbols
        LIBRARY_OUTPUT_DIRECTORY ${out_dir})
endfunction()
chess_plugin(chess_plugin_material material ${PROJECT_SOURCE_DIR}/plugins/material.c ${_plugin_out})
chess_plugin(chess_plugin_center center ${PROJECT_SOURCE_DIR}/plugins/center.c ${_plugin_out})

# ---- the default opening book, built from text at build time ---------------
add_custom_command(
    OUTPUT ${_book}
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_stage}/${CHESSCPP_DATA_SUBDIR}"
    COMMAND chess_book_build ${PROJECT_SOURCE_DIR}/data/openings.txt ${_book}
    DEPENDS chess_book_build ${PROJECT_SOURCE_DIR}/data/openings.txt
    COMMENT "Building the opening book")
add_custom_target(chess_book ALL DEPENDS ${_book})

# ---- systemd units -----------------------------------------------------------
set(CHESSCPP_UNIT_SBINDIR "/usr/${CMAKE_INSTALL_SBINDIR}")  # the .deb installs to /usr
configure_file(${PROJECT_SOURCE_DIR}/packaging/systemd/chess-analyzerd.service.in
               ${CMAKE_CURRENT_BINARY_DIR}/chess-analyzerd.service @ONLY)

# ---- install (FHS layout) ----------------------------------------------------
#   /usr/sbin/chess_analyzerd                  system daemon
#   /usr/bin/chess_analyze                     user command
#   /usr/lib/chesscpp/plugins/*.so             private shared objects (not in the linker's path)
#   /usr/share/chesscpp/book.bin               architecture-independent data
#   /usr/lib/systemd/system/*.{service,socket} units shipped by packages (/etc/systemd is the admin's)
install(TARGETS chess_analyzerd RUNTIME DESTINATION ${CMAKE_INSTALL_SBINDIR})
install(TARGETS chess_analyze RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS chess_plugin_material chess_plugin_center LIBRARY DESTINATION ${CHESSCPP_PLUGIN_SUBDIR})
install(FILES ${_book} DESTINATION ${CHESSCPP_DATA_SUBDIR})
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/chess-analyzerd.service
              ${PROJECT_SOURCE_DIR}/packaging/systemd/chess-analyzerd.socket
        DESTINATION lib/systemd/system)

# ---- tests -------------------------------------------------------------------
# Deliberately broken plugins, for the loader's error paths.
chess_plugin(chess_test_plugin_future future_abi ${PROJECT_SOURCE_DIR}/tests/plugins/bad_plugins.c ${CMAKE_BINARY_DIR}/test_plugins)
target_compile_definitions(chess_test_plugin_future PRIVATE FUTURE_ABI)
chess_plugin(chess_test_plugin_noentry no_entry ${PROJECT_SOURCE_DIR}/tests/plugins/bad_plugins.c ${CMAKE_BINARY_DIR}/test_plugins)
target_compile_definitions(chess_test_plugin_noentry PRIVATE NO_ENTRY)

chess_test(daemon_tests track6 ${PROJECT_SOURCE_DIR}/tests/daemon_tests.cpp)
target_include_directories(daemon_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
target_link_libraries(daemon_tests PRIVATE chess_daemon)
add_dependencies(daemon_tests chess_analyzerd chess_analyze chess_book
    chess_plugin_material chess_plugin_center chess_test_plugin_future chess_test_plugin_noentry)
target_compile_definitions(daemon_tests PRIVATE
    CHESSCPP_ANALYZERD="$<TARGET_FILE:chess_analyzerd>"
    CHESSCPP_ANALYZE="$<TARGET_FILE:chess_analyze>"
    CHESSCPP_PLUGIN_DIR="${_plugin_out}"
    CHESSCPP_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/test_plugins"
    CHESSCPP_BOOK="${_book}")

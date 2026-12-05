# Track 5: async and coroutines.
#
# chess_async: hand-written coroutines (Task, Generator, when_all/when_any)
# and a small thread pool. Standard C++ only; always built.
add_library(chess_async
    thread_pool.cpp
    move_walk.cpp
)
target_link_libraries(chess_async PUBLIC chess_engine)

# chess_asio_engine: the engine client rewritten on standalone Asio with
# co_await. Optional: built only when Asio is installed (vcpkg: asio).
find_package(asio CONFIG QUIET)
if(NOT asio_FOUND)
    # Distro packages (Ubuntu: libasio-dev) ship only the header, no CMake config.
    find_path(ASIO_INCLUDE_DIR asio.hpp)
    if(ASIO_INCLUDE_DIR)
        add_library(asio::asio INTERFACE IMPORTED)
        target_include_directories(asio::asio INTERFACE "${ASIO_INCLUDE_DIR}")
        find_package(Threads REQUIRED)
        target_link_libraries(asio::asio INTERFACE Threads::Threads)
        set(asio_FOUND ON)
    endif()
endif()
if(asio_FOUND)
    add_library(chess_asio_engine
        async_process.cpp
        asio_uci_engine.cpp
    )
    target_link_libraries(chess_asio_engine PUBLIC chess_async asio::asio)
    # Standalone Asio (no Boost); target Windows 10+ so Asio needn't guess.
    target_compile_definitions(chess_asio_engine PUBLIC ASIO_STANDALONE ASIO_NO_DEPRECATED
        $<$<PLATFORM_ID:Windows>:_WIN32_WINNT=0x0A00>)
    set(CHESSCPP_HAS_ASIO ON PARENT_SCOPE)
else()
    message(STATUS "Asio not found: skipping chess_asio_engine (track 5, part 2)")
    set(CHESSCPP_HAS_ASIO OFF PARENT_SCOPE)
endif()

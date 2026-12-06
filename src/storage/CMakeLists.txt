# Track 12: persistence. chess_storage depends on chess_core only.
# Its third-party dependencies are optional:
#   SQLite        required for this folder (skipped with a message if missing)
#   nlohmann-json JSON import/export        (CHESSCPP_HAS_JSON)
#   libpqxx       the PostgreSQL backend    (CHESSCPP_HAS_POSTGRES)

# ---------------------------------------------------------------------------
# version.hpp: semver from project(VERSION) + the git commit, generated here.
# ---------------------------------------------------------------------------
set(CHESSCPP_VERSION_MAJOR ${PROJECT_VERSION_MAJOR})
set(CHESSCPP_VERSION_MINOR ${PROJECT_VERSION_MINOR})
set(CHESSCPP_VERSION_PATCH ${PROJECT_VERSION_PATCH})
foreach(_part MAJOR MINOR PATCH)
    if("${CHESSCPP_VERSION_${_part}}" STREQUAL "")
        set(CHESSCPP_VERSION_${_part} 0)
    endif()
endforeach()

set(CHESSCPP_GIT_HASH "unknown")
set(CHESSCPP_GIT_DIRTY false)
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        OUTPUT_VARIABLE _hash OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE _rc)
    if(_rc EQUAL 0 AND _hash)
        set(CHESSCPP_GIT_HASH "${_hash}")
        execute_process(COMMAND "${GIT_EXECUTABLE}" status --porcelain --untracked-files=no
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            OUTPUT_VARIABLE _status OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(_status)
            set(CHESSCPP_GIT_DIRTY true)
        endif()
        # Re-run CMake when HEAD moves (new commit, checkout), so the hash stays current.
        execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --absolute-git-dir
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            OUTPUT_VARIABLE _git_dir OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        foreach(_f HEAD logs/HEAD)
            if(EXISTS "${_git_dir}/${_f}")
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_git_dir}/${_f}")
            endif()
        endforeach()
    endif()
endif()
set(CHESSCPP_VERSION_FULL
    "${CHESSCPP_VERSION_MAJOR}.${CHESSCPP_VERSION_MINOR}.${CHESSCPP_VERSION_PATCH}+${CHESSCPP_GIT_HASH}")
if(CHESSCPP_GIT_DIRTY)
    string(APPEND CHESSCPP_VERSION_FULL "-dirty")
endif()
configure_file(version.hpp.in "${PROJECT_BINARY_DIR}/generated/chesscpp/version.hpp" @ONLY)

add_library(chess_version INTERFACE)
target_include_directories(chess_version INTERFACE "${PROJECT_BINARY_DIR}/generated")

# ---------------------------------------------------------------------------
# chess_storage
# ---------------------------------------------------------------------------
find_package(unofficial-sqlite3 CONFIG QUIET)  # vcpkg
if(TARGET unofficial::sqlite3::sqlite3)
    set(_sqlite unofficial::sqlite3::sqlite3)
else()
    find_package(SQLite3 QUIET)                # CMake's module: apt install libsqlite3-dev
    if(TARGET SQLite::SQLite3)
        set(_sqlite SQLite::SQLite3)
    endif()
endif()
if(NOT _sqlite)
    message(STATUS "SQLite not found: skipping chess_storage, chess_db and the track12 tests "
                   "(vcpkg install sqlite3, or apt install libsqlite3-dev)")
    return()
endif()

add_library(chess_storage
    sqlite.cpp
    migrations.cpp
    repository.cpp
    sqlite_repository.cpp
    outbox.cpp
)
target_link_libraries(chess_storage PUBLIC chess_core chess_version PRIVATE ${_sqlite})

find_package(nlohmann_json CONFIG QUIET)
if(TARGET nlohmann_json::nlohmann_json)
    target_sources(chess_storage PRIVATE json_io.cpp)
    target_link_libraries(chess_storage PRIVATE nlohmann_json::nlohmann_json)
    target_compile_definitions(chess_storage PUBLIC CHESSCPP_HAS_JSON=1)
else()
    message(STATUS "nlohmann-json not found: chess_storage builds without JSON import/export")
endif()

find_package(libpqxx CONFIG QUIET)                 # vcpkg
if(NOT TARGET libpqxx::pqxx)
    # Ubuntu's libpqxx-dev ships only a pkg-config file.
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(PQXX QUIET IMPORTED_TARGET libpqxx)
        if(TARGET PkgConfig::PQXX)
            add_library(libpqxx::pqxx ALIAS PkgConfig::PQXX)
        endif()
    endif()
endif()
if(TARGET libpqxx::pqxx AND WIN32)
    # Windows: the backend goes into its own DLL so that pqxx.lib never reaches
    # the link line of our programs (see the comment in pg_repository.hpp).
    add_library(chess_storage_pg SHARED pg_repository.cpp repository.cpp)
    target_link_libraries(chess_storage_pg PUBLIC chess_core PRIVATE libpqxx::pqxx)
    target_compile_definitions(chess_storage_pg
        PRIVATE CHESSCPP_PG_BUILDING
        PUBLIC CHESSCPP_HAS_POSTGRES=1 CHESSCPP_PG_SHARED)
    target_link_libraries(chess_storage PUBLIC chess_storage_pg)
elseif(TARGET libpqxx::pqxx)
    target_sources(chess_storage PRIVATE pg_repository.cpp)
    target_link_libraries(chess_storage PRIVATE libpqxx::pqxx)
    target_compile_definitions(chess_storage PUBLIC CHESSCPP_HAS_POSTGRES=1)
    # libpqxx's exception constructors take a std::source_location only if the
    # *library* was compiled with C++20. Ubuntu's 7.8 was not, but our C++23
    # compile sees the C++20 declarations: the link then fails. Detect it
    # (pkg-config installs only; vcpkg builds libpqxx with our standard).
    if(PQXX_FOUND)
        include(CheckCXXSourceCompiles)
        set(CMAKE_REQUIRED_INCLUDES ${PQXX_INCLUDE_DIRS})
        set(CMAKE_REQUIRED_LIBRARIES ${PQXX_LINK_LIBRARIES})
        check_cxx_source_compiles([[
            #include <pqxx/except>
            int main() { pqxx::usage_error e{"x"}; return e.what()[0] == 0; }
        ]] CHESSCPP_PQXX_SOURCE_LOCATION_LINKS)
        unset(CMAKE_REQUIRED_INCLUDES)
        unset(CMAKE_REQUIRED_LIBRARIES)
    endif()
    if(PQXX_FOUND AND NOT CHESSCPP_PQXX_SOURCE_LOCATION_LINKS)
        set_source_files_properties(pg_repository.cpp PROPERTIES
            COMPILE_DEFINITIONS CHESSCPP_PQXX_NO_SOURCE_LOCATION)
    endif()
else()
    target_sources(chess_storage PRIVATE pg_repository.cpp)  # a stub: returns ErrorCode::Unavailable
    message(STATUS "libpqxx not found: chess_storage builds without the PostgreSQL backend")
endif()

# chess_db: the command-line front end.
add_executable(chess_db "${PROJECT_SOURCE_DIR}/apps/chess_db.cpp")
target_link_libraries(chess_db PRIVATE chess_storage)

# Tests (the chess_test() helper is defined in the top-level CMakeLists.txt).
if(COMMAND chess_test)
    # The PostgreSQL tests read CHESSCPP_PG_URL from the environment ctest runs in,
    # and share that one database: the lock keeps ctest -j from interleaving them.
    chess_test(storage_tests track12 "${PROJECT_SOURCE_DIR}/tests/storage_tests.cpp" RESOURCE_LOCK chess_db)
    target_link_libraries(storage_tests PRIVATE chess_storage)
endif()

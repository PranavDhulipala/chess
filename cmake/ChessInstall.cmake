# Installing chess_core as a CMake package (track 3).
#
#   cmake --install build/local --config Release --prefix C:/somewhere --component chess
#
# installs
#   include/core/*.hpp
#   lib/chess_core.lib            (lib/libchess_core.a, or the .so / .dll + import lib)
#   lib/cmake/chess/chessConfig.cmake, chessConfigVersion.cmake, chessTargets*.cmake
#
# and another project then uses it with
#   find_package(chess CONFIG REQUIRED)
#   target_link_libraries(app PRIVATE chess::core)
# (see examples/consumer/). The install.consumer test does exactly that.

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(CHESS_CMAKE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/chess")

# BEGIN SOLUTION(track3): Install chess_core into an export set, its headers, and a relocatable chessConfig.cmake + version file.
install(TARGETS chess_core
    EXPORT chessTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT chess
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT chess
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT chess
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
# The public headers keep their "core/..." paths, matching #include "core/position.hpp".
install(DIRECTORY "${PROJECT_SOURCE_DIR}/src/core/"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/core"
    COMPONENT chess
    FILES_MATCHING PATTERN "*.hpp")
# chessTargets.cmake defines the imported target chess::core (one
# chessTargets-<config>.cmake per installed configuration).
install(EXPORT chessTargets
    NAMESPACE chess::
    DESTINATION "${CHESS_CMAKE_DIR}"
    COMPONENT chess)
configure_package_config_file(
    "${PROJECT_SOURCE_DIR}/cmake/chessConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/chessConfig.cmake"
    INSTALL_DESTINATION "${CHESS_CMAKE_DIR}")
# 0.x versions: a new minor version may break the API, so only accept the same minor.
write_basic_package_version_file(
    "${PROJECT_BINARY_DIR}/chessConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion)
install(FILES
    "${PROJECT_BINARY_DIR}/chessConfig.cmake"
    "${PROJECT_BINARY_DIR}/chessConfigVersion.cmake"
    DESTINATION "${CHESS_CMAKE_DIR}"
    COMPONENT chess)
# END SOLUTION

# Track 11: reproducible builds. The same commit, built twice (in different
# directories, at different times), gives byte-identical binaries and .deb.
#
#   tools/check-reproducible.sh      builds twice and compares
#
# Sources of non-determinism, and what removes them:
#   absolute paths in __FILE__, assert messages and debug info
#                         -ffile-prefix-map=<dir>=.  (here)
#   timestamps (__DATE__, archive members, .deb file times)
#                         SOURCE_DATE_EPOCH (the scripts set it from the commit
#                         time; GCC uses it for __DATE__/__TIME__, CPack/dpkg for
#                         file times), and "ar D" (zero times/uids in .a files)
#   the build id          derived from the content (--build-id=sha1), so it is
#                         stable once everything else is
#   file order, locale, umask    the scripts fix them (LC_ALL=C, umask 022)
#   the git hash in version.hpp  same commit = same hash (a dirty tree is marked)
#
# MSVC: /Brepro makes the PE timestamp a content hash. PDB paths still embed
# the build directory; Windows artifacts are not checked byte-for-byte.

option(CHESSCPP_REPRODUCIBLE "Strip build paths and timestamps from the binaries (reproducible builds)" OFF)

if(CHESSCPP_REPRODUCIBLE)
    if(MSVC)
        add_compile_options(/Brepro)
        add_link_options(/Brepro)
    else()
        # Most specific last: GCC uses the last -ffile-prefix-map that matches,
        # and the build directory may be inside the source directory.
        add_compile_options(
            "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=."
            "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build")
        add_link_options(-Wl,--build-id=sha1)
        foreach(lang C CXX)
            set(CMAKE_${lang}_ARCHIVE_CREATE "<CMAKE_AR> qcD <TARGET> <LINK_FLAGS> <OBJECTS>")
            set(CMAKE_${lang}_ARCHIVE_APPEND "<CMAKE_AR> qD <TARGET> <LINK_FLAGS> <OBJECTS>")
            set(CMAKE_${lang}_ARCHIVE_FINISH "<CMAKE_RANLIB> -D <TARGET>")
        endforeach()
    endif()
    if(DEFINED ENV{SOURCE_DATE_EPOCH})
        message(STATUS "CHESSCPP_REPRODUCIBLE: SOURCE_DATE_EPOCH=$ENV{SOURCE_DATE_EPOCH}")
    else()
        message(STATUS "CHESSCPP_REPRODUCIBLE: set SOURCE_DATE_EPOCH (e.g. git log -1 --format=%ct) for fixed timestamps")
    endif()
endif()

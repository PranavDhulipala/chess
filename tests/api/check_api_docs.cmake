# cmake -DSOURCE_DIR=<repo> -P check_api_docs.cmake
#
# Track 12: docs/api/chess_core.md must classify every header in src/core
# (as `core/<name>.hpp` in one of its tables), and must not list headers that
# no longer exist. A new header without a decision "public or internal?" fails
# this test.

file(READ "${SOURCE_DIR}/docs/api/chess_core.md" doc)
file(GLOB headers RELATIVE "${SOURCE_DIR}/src" "${SOURCE_DIR}/src/core/*.hpp")

set(errors "")
foreach(h IN LISTS headers)
    string(FIND "${doc}" "`${h}`" pos)
    if(pos EQUAL -1)
        string(APPEND errors "  ${h}: not in docs/api/chess_core.md (is it public or internal?)\n")
    endif()
endforeach()

string(REGEX MATCHALL "`core/[a-z_]+\\.hpp`" mentioned "${doc}")
list(REMOVE_DUPLICATES mentioned)
foreach(m IN LISTS mentioned)
    string(REPLACE "`" "" m "${m}")
    if(NOT EXISTS "${SOURCE_DIR}/src/${m}")
        string(APPEND errors "  ${m}: listed in docs/api/chess_core.md but does not exist\n")
    endif()
endforeach()

if(errors)
    message(FATAL_ERROR "The chess_core API document is out of date:\n${errors}")
endif()
list(LENGTH headers n)
message(STATUS "docs/api/chess_core.md classifies all ${n} headers of src/core")

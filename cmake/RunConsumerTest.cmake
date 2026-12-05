# The install.consumer test (track 3), run with  cmake -P  by CTest:
#   1. install the "chess" component of this build into a fresh prefix,
#   2. configure and build examples/consumer against it with find_package(chess),
#   3. run the consumer and check its output.
# If this passes, the package really works from outside the source tree.
#
# Inputs (-D...): BUILD_DIR, SOURCE_DIR, WORK_DIR, CONFIG, GENERATOR,
#                 PLATFORM (may be empty), CXX_COMPILER (may be empty)

foreach(var BUILD_DIR SOURCE_DIR WORK_DIR CONFIG GENERATOR)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "RunConsumerTest.cmake: ${var} is not set")
    endif()
endforeach()

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "Command failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
    set(LAST_OUTPUT "${out}" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE "${WORK_DIR}")
set(prefix "${WORK_DIR}/prefix")

run("${CMAKE_COMMAND}" --install "${BUILD_DIR}" --config "${CONFIG}" --prefix "${prefix}" --component chess)

set(configure_args -S "${SOURCE_DIR}/examples/consumer" -B "${WORK_DIR}/build" -G "${GENERATOR}"
    "-DCMAKE_PREFIX_PATH=${prefix}" "-DCMAKE_BUILD_TYPE=${CONFIG}")
if(PLATFORM)
    list(APPEND configure_args -A "${PLATFORM}")
endif()
if(CXX_COMPILER AND NOT GENERATOR MATCHES "Visual Studio")
    list(APPEND configure_args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
run("${CMAKE_COMMAND}" ${configure_args})
run("${CMAKE_COMMAND}" --build "${WORK_DIR}/build" --config "${CONFIG}")

# Multi-config generators put the program in a <config> subfolder.
find_program(consumer NAMES chess_consumer PATHS "${WORK_DIR}/build/${CONFIG}" "${WORK_DIR}/build" NO_DEFAULT_PATH)
if(NOT consumer)
    message(FATAL_ERROR "chess_consumer was not built")
endif()
run("${consumer}")
message(STATUS "${LAST_OUTPUT}")
if(NOT LAST_OUTPUT MATCHES "perft\\(3\\) = 8902")
    message(FATAL_ERROR "Unexpected output from chess_consumer:\n${LAST_OUTPUT}")
endif()

# Track 10C: Python bindings. Builds the `chesscpp` extension module (and the
# lifetime lab's `lifetime_lab` module) if pybind11 is found; otherwise skips.
#
#   python -m venv .venv && .venv/bin/pip install pybind11 numpy pytest
#   cmake --preset ... -DPython_EXECUTABLE=$PWD/.venv/bin/python
#
# or build a wheel from the repository root with `pip install .`
# (pyproject.toml, scikit-build-core).

find_package(Python 3.8 COMPONENTS Interpreter Development.Module QUIET)
if(Python_FOUND AND NOT pybind11_DIR)
    # pip's pybind11 knows where its CMake files are.
    execute_process(COMMAND "${Python_EXECUTABLE}" -m pybind11 --cmakedir
        OUTPUT_VARIABLE _pybind11_dir OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _rc ERROR_QUIET)
    if(_rc EQUAL 0 AND EXISTS "${_pybind11_dir}")
        set(pybind11_DIR "${_pybind11_dir}" CACHE PATH "pybind11's CMake package directory")
    endif()
endif()
if(Python_FOUND)
    find_package(pybind11 CONFIG QUIET)
endif()
if(NOT pybind11_FOUND)
    message(STATUS "pybind11 (or Python development files) not found: skipping the Python bindings "
                   "(pip install pybind11, or set -DPython_EXECUTABLE to a venv's python that has it)")
    return()
endif()
message(STATUS "Python bindings: pybind11 ${pybind11_VERSION}, Python ${Python_VERSION} (${Python_EXECUTABLE})")

# The modules are shared objects: the static libraries they link need -fPIC on Linux.
set_target_properties(chess_core chess_nnue PROPERTIES POSITION_INDEPENDENT_CODE ON)

# All modules land in one directory, so PYTHONPATH needs one entry.
set(_module_dir "${PROJECT_BINARY_DIR}/python")
if(CMAKE_CONFIGURATION_TYPES)
    string(APPEND _module_dir "/$<CONFIG>")
endif()

# The Qt app already owns the target name "chesscpp": the module target is
# chesscpp_python, its file is still chesscpp.<ext> (the name Python imports).
pybind11_add_module(chesscpp_python module.cpp)
target_link_libraries(chesscpp_python PRIVATE chess_nnue)
set_target_properties(chesscpp_python PROPERTIES OUTPUT_NAME chesscpp LIBRARY_OUTPUT_DIRECTORY "${_module_dir}")
# For `pip install .` (scikit-build-core installs the "python" component only).
install(TARGETS chesscpp_python LIBRARY DESTINATION . COMPONENT python)

# The track-10 lab: a lifetime bug across the Python/C++ boundary.
pybind11_add_module(lifetime_lab "${PROJECT_SOURCE_DIR}/labs/track10/lifetime_lab.cpp")
target_link_libraries(lifetime_lab PRIVATE chess_core)
set_target_properties(lifetime_lab PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${_module_dir}")

# The pytest suite, if this Python has pytest and numpy.
execute_process(COMMAND "${Python_EXECUTABLE}" -c "import pytest, numpy"
    RESULT_VARIABLE _have_pytest OUTPUT_QUIET ERROR_QUIET)
if(_have_pytest EQUAL 0)
    add_test(NAME python_tests
        COMMAND "${Python_EXECUTABLE}" -m pytest -q -p no:cacheprovider "${PROJECT_SOURCE_DIR}/python/tests")
    set_tests_properties(python_tests PROPERTIES
        LABELS track10
        ENVIRONMENT_MODIFICATION "PYTHONPATH=path_list_prepend:$<TARGET_FILE_DIR:chesscpp_python>")
else()
    message(STATUS "pytest/numpy not importable by ${Python_EXECUTABLE}: the Python tests are not registered with CTest")
endif()

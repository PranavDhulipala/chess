# NNUE evaluation on the CPU (scalar, AVX2) and the GPU. chess_nnue depends on chess_core only.
#
#   chess_nnue         the evaluator: scalar + AVX2 kernels (runtime dispatch),
#                      batched CPU evaluation, the weights file
#   chess_nnue_cuda    optional: batched evaluation on an NVIDIA GPU, built
#                      only if CMake finds a CUDA compiler
#   chess_nnue_train   the trainer (train/), and the nnue_train program

add_library(chess_nnue
    network.cpp
    features.cpp
    cpu.cpp
    evaluator.cpp
    batch.cpp
    kernels_scalar.cpp
)
target_link_libraries(chess_nnue PUBLIC chess_core)

# The AVX2 kernels: x86-64 only, and only this one file gets the AVX2 flag.
# The rest of the library (and the program) stays runnable on any x86-64 CPU;
# Evaluator picks the AVX2 kernels at run time if the CPU has them.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64|amd64|x64)$" AND NOT CHESS_WEB)
    target_sources(chess_nnue PRIVATE kernels_avx2.cpp)
    if(MSVC)
        set_source_files_properties(kernels_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    else()
        set_source_files_properties(kernels_avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2")
    endif()
    target_compile_definitions(chess_nnue PRIVATE CHESS_NNUE_HAS_AVX2=1)
else()
    message(STATUS "chess_nnue: not an x86-64 target (${CMAKE_SYSTEM_PROCESSOR}): scalar kernels only")
endif()

# Optional CUDA backend. CHESS_CUDA:
#   AUTO (default)  build it if CMake finds a CUDA compiler, skip otherwise
#   ON              require it (the linux-gcc-cuda preset): fail if missing
#   OFF             never build it
#
# The CUDA compiler is nvcc, or clang (no nvcc needed, any host compiler):
#   -DCMAKE_CUDA_COMPILER=clang++ -DCMAKE_CUDA_ARCHITECTURES=86
#   -DCUDAToolkit_ROOT=/usr/local/cuda-12.5
set(CHESS_CUDA AUTO CACHE STRING "Build the CUDA backend: AUTO, ON or OFF")
set_property(CACHE CHESS_CUDA PROPERTY STRINGS AUTO ON OFF)
if(CHESS_WEB)  # no GPU in the browser
    set(CHESS_CUDA OFF)
endif()
if(NOT CHESS_CUDA STREQUAL "OFF")
    include(CheckLanguage)
    check_language(CUDA)
    if(NOT CMAKE_CUDA_COMPILER AND CHESS_CUDA STREQUAL "ON")
        message(FATAL_ERROR "CHESS_CUDA=ON but no CUDA compiler was found. Install the CUDA toolkit and "
                            "put nvcc on PATH, or pass -DCMAKE_CUDA_COMPILER=/usr/local/cuda/bin/nvcc "
                            "(or clang++ with -DCUDAToolkit_ROOT=<toolkit>).")
    endif()
endif()
if(NOT CHESS_CUDA STREQUAL "OFF" AND CMAKE_CUDA_COMPILER)
    # GPU architectures: yours if given (-DCMAKE_CUDA_ARCHITECTURES=86); else
    # "native" (the GPU in this machine) when nvidia-smi sees one; else the
    # portable fallback "all-major" (every major architecture: slower build).
    if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
        execute_process(COMMAND nvidia-smi --query-gpu=compute_cap --format=csv,noheader
            RESULT_VARIABLE _smi_rc OUTPUT_QUIET ERROR_QUIET)
        if(_smi_rc EQUAL 0)
            set(CMAKE_CUDA_ARCHITECTURES native CACHE STRING "CUDA architectures")
        else()
            set(CMAKE_CUDA_ARCHITECTURES all-major CACHE STRING "CUDA architectures")
        endif()
    endif()
    enable_language(CUDA)
    find_package(CUDAToolkit REQUIRED)
    add_library(chess_nnue_cuda STATIC cuda/cuda_backend.cu)
    # nvcc doesn't speak C++23: cuda_backend.hpp/.cu stick to C++17.
    set_target_properties(chess_nnue_cuda PROPERTIES CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED ON)
    target_include_directories(chess_nnue_cuda PUBLIC "${PROJECT_SOURCE_DIR}/include")
    target_link_libraries(chess_nnue_cuda PUBLIC CUDA::cudart)
    target_compile_definitions(chess_nnue_cuda PUBLIC CHESS_HAS_CUDA=1)
    # clang knows CUDA versions up to its own release; a newer toolkit works
    # but warns on every file ("only partially supported").
    if(CMAKE_CUDA_COMPILER_ID STREQUAL "Clang")
        target_compile_options(chess_nnue_cuda PUBLIC $<$<COMPILE_LANGUAGE:CUDA>:-Wno-unknown-cuda-version>)
    endif()
    message(STATUS "chess_nnue: building the CUDA backend (${CMAKE_CUDA_COMPILER}, "
                   "architectures: ${CMAKE_CUDA_ARCHITECTURES})")
else()
    message(STATUS "chess_nnue: CUDA backend not built (CHESS_CUDA=${CHESS_CUDA}; no CUDA compiler or "
                   "disabled): the CPU backends cover everything")
endif()

# The trainer and the nnue_train program.
if(NOT CHESS_WEB)
    add_subdirectory(train)
endif()

# chess_nnue_train: the NNUE trainer (float network, backprop, Adam,
# quantization, the .cctd data file, the training loop). Depends only on
# chess_nnue and chess_core: labellers that need a search live elsewhere.
#
# The reusable pieces (random.hpp, dense.hpp, adam.hpp) know nothing about
# chess, so other small networks can use them too.

add_library(chess_nnue_train
    adam.cpp
    float_network.cpp
    backprop.cpp
    quantize.cpp
    labels.cpp
    positions.cpp
    data_file.cpp
    trainer.cpp
)
target_link_libraries(chess_nnue_train PUBLIC chess_nnue Threads::Threads)

# The GPU trainer, when the CUDA backend is built (src/nnue/CMakeLists.txt
# finds the CUDA compiler: nvcc, or clang with CUDAToolkit_ROOT).
# cuda_trainer.cu is C++17 (its header is shared with the C++23 side);
# gpu_trainer.cpp adapts it to the C++23 TrainerBackend.
if(TARGET chess_nnue_cuda)
    add_library(chess_nnue_train_cuda STATIC cuda/cuda_trainer.cu cuda/gpu_trainer.cpp)
    set_target_properties(chess_nnue_train_cuda PROPERTIES CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED ON)
    target_link_libraries(chess_nnue_train_cuda PUBLIC chess_nnue_train CUDA::cudart)
    target_compile_definitions(chess_nnue_train_cuda PUBLIC CHESS_HAS_CUDA_TRAINER=1)
    if(CMAKE_CUDA_COMPILER_ID STREQUAL "Clang")
        target_compile_options(chess_nnue_train_cuda PRIVATE $<$<COMPILE_LANGUAGE:CUDA>:-Wno-unknown-cuda-version>)
    endif()
endif()

add_executable(nnue_train nnue_train.cpp)
target_link_libraries(nnue_train PRIVATE chess_nnue_train)
if(TARGET chess_nnue_train_cuda)
    target_link_libraries(nnue_train PRIVATE chess_nnue_train_cuda)
endif()

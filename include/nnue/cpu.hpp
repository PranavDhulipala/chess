/**
 * @file cpu.hpp
 * @brief What the CPU we run on can do, for runtime dispatch.
 *
 * Compiling a file with /arch:AVX2 only lets the *compiler* use AVX2; whether
 * the *CPU* has it is known only at run time. Asking the CPU (CPUID) and the
 * OS (XGETBV: does it save the 256-bit YMM registers on a context switch?)
 * lets one binary use AVX2 where it exists and fall back elsewhere.
 */
#pragma once

namespace chess::nnue {

/** @brief The instruction-set extensions the kernels care about. */
struct CpuFeatures {
    bool avx2 = false;  // the CPU has AVX2 and the OS saves the YMM registers
};

/**
 * @brief The features of this CPU.
 * @return Detected on the first call, then cached; safe from any thread.
 */
const CpuFeatures& cpu_features();

}  // namespace chess::nnue

#pragma once
// What the CPU we run on can do (track 10A: runtime dispatch).
//
// Compiling a file with /arch:AVX2 only lets the *compiler* use AVX2; whether
// the *CPU* has it is known only at run time. Asking the CPU (CPUID) and the
// OS (XGETBV: does it save the 256-bit YMM registers on a context switch?)
// lets one binary use AVX2 where it exists and fall back elsewhere.

namespace chess::nnue {

struct CpuFeatures {
    bool avx2 = false;
};

// Detected once, then cached.
const CpuFeatures& cpu_features();

}  // namespace chess::nnue

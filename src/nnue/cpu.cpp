/**
 * @file cpu.cpp
 * @brief Detects AVX2 with CPUID and XGETBV (MSVC) or the GCC/Clang builtins.
 */
#include "nnue/cpu.hpp"

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <immintrin.h>  // _xgetbv
#include <intrin.h>     // __cpuid, __cpuidex
#define CHESS_X86_MSVC 1
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
#define CHESS_X86_GCC 1
#endif

namespace chess::nnue {

namespace {

CpuFeatures detect() {
    CpuFeatures f;
#if defined(CHESS_X86_MSVC)
    int info[4];
    __cpuid(info, 0);
    const int max_leaf = info[0];
    if (max_leaf < 7) return f;
    __cpuid(info, 1);
    const bool osxsave = (info[2] & (1 << 27)) != 0;
    const bool avx = (info[2] & (1 << 28)) != 0;
    // XCR0 bits 1 and 2: the OS saves and restores the XMM and YMM registers.
    const bool os_saves_ymm = osxsave && (_xgetbv(0) & 0x6) == 0x6;
    __cpuidex(info, 7, 0);
    f.avx2 = avx && os_saves_ymm && (info[1] & (1 << 5)) != 0;
#elif defined(CHESS_X86_GCC)
    // GCC and Clang do the same CPUID + XGETBV dance for us.
    __builtin_cpu_init();
    f.avx2 = __builtin_cpu_supports("avx2");
#endif
    return f;
}

}  // namespace

const CpuFeatures& cpu_features() {
    static const CpuFeatures features = detect();  // thread-safe "magic static"
    return features;
}

}  // namespace chess::nnue

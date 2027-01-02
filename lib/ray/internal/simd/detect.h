#pragma once

#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
#define RAY_CPU_X86
#endif

namespace Ray {
struct CpuFeatures {
    unsigned sse2_supported : 1;
    unsigned sse3_supported : 1;
    unsigned ssse3_supported : 1;
    unsigned sse41_supported : 1;
    unsigned avx_supported : 1;
    unsigned avx2_supported : 1;
    unsigned avx512_supported : 1;
    unsigned avx512fp16_supported : 1;
};

CpuFeatures GetCpuFeatures();
} // namespace Ray

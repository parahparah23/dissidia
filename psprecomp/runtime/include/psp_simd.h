#pragma once
// SIMD kernels for the CPU-heavy per-frame loops (issue #159 follow-up), each with a plain scalar reference.
//
// Levels: SCALAR (reference code), BASE (SSE2 on x86-64, NEON on arm64), AVX2 (x86 only, picked by cpuid, or always in
// an x86-64-v3 build). PSPRECOMP_SIMD=0 forces scalar, =1 caps at BASE, anything else or unset = the best the CPU has.
//
// Every kernel is BIT-EXACT against its scalar reference: no FMA, no reassociation, the same IEEE operations in the same order
// (the build compiles with -ffp-contract=off; the AVX2 functions are compiled for "avx2" only, which has no FMA instructions).
// tests/simd_fast/ compares all levels over random + real inputs.
#include <cstddef>
#include <cstdint>

#if defined(__x86_64__) || defined(_M_X64)
#define PSP_SIMD_X86 1
#elif defined(__aarch64__)
#define PSP_SIMD_NEON 1
#endif

namespace psp_simd {

enum Level { L_SCALAR = 0, L_BASE = 1, L_AVX2 = 2 };

int level();                  // the level in use (decided once)
const char* level_name();     // "scalar" | "sse2" | "neon" | "avx2"
int max_level();              // the best level this CPU / build offers, ignoring PSPRECOMP_SIMD (tests)
const char* level_name(int lvl);
bool verify_on();             // PSPRECOMP_SIMD_VERIFY=1: every call also runs the scalar reference and compares (live-data check, "[SIMD]" lines)
void verify_note(const char* what, bool ok);   // counts a comparison; prints the first mismatches and a summary every 1M calls

// dst[i] = a[i] + (b[i] - a[i]) * t   (the interpolation of the 30 Hz logic frames, psp_ge_draw.cpp ip_lerp)
using LerpFn = void (*)(float* dst, const float* a, const float* b, float t, int n);
LerpFn lerp_fn(int lvl);
LerpFn lerp_active();           // lerp_fn(level()), or the verifying wrapper
inline void lerp(float* dst, const float* a, const float* b, float t, int n) {
    static const LerpFn f = lerp_active();
    f(dst, a, b, t, n);
}

// Float RGBA pixels (r,g,b 0..255, a 0..1) -> RGBA8 words, as menu_layer.cpp MenuLayer::convert: a pixel with a <= 0 is 0, else each
// colour channel is uint(min(255, max(0, v + 0.5))) and alpha uint(min(255, a * 255 + 0.5)).
using ConvertFn = void (*)(const float* px, uint32_t* out, int n);
ConvertFn convert_fn(int lvl);
ConvertFn convert_active();
inline void convert_rgba(const float* px, uint32_t* out, int n) {
    static const ConvertFn f = convert_active();
    f(px, out, n);
}

// MenuLayer::put_nb over a row of n pixels with per-pixel colours in planes (r, g, b, ca). Per x: a = ca[x] * cov *
// opacity; skipped if a <= 0, else clamped to 1 and blended at dst + 4x exactly as put_nb does. *first / *last = first
// and last x not skipped (-1 / -1 if none).
using BlendRowFn = void (*)(float* dst, const float* r, const float* g, const float* b, const float* ca, int n, float cov, float opacity, int* first,
                            int* last);
BlendRowFn blend_row_fn(int lvl);
BlendRowFn blend_row_active();
inline void blend_row(float* dst, const float* r, const float* g, const float* b, const float* ca, int n, float cov, float opacity, int* first, int* last) {
    static const BlendRowFn f = blend_row_active();
    f(dst, r, g, b, ca, n, cov, opacity, first, last);
}

}  // namespace psp_simd

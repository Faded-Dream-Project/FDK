/*
 * FDK — the render kernels with runtime CPU dispatch (Phase 5).
 *
 * One source file, raw C intrinsics, no asm: the opaque fill span
 * exists in a scalar form and in SSE2 / AVX2 (x86-64) and NEON
 * (aarch64) forms; GCC's per-function target attributes keep the
 * non-baseline forms out of the generic code. Dispatch happens once
 * at fdk_init from __builtin_cpu_supports (SSE2 is x86-64 baseline,
 * NEON is aarch64 baseline), FDK_SIMD=<name> pins one for tests, and
 * fdk_cpu_features() names the choice.
 *
 * Bit-exactness: the fill stores the color as-is. The glyph blend
 * stays scalar on purpose — its non-premultiplied source-over over
 * translucent destinations is a per-pixel formula with a data-dependent
 * division, not a fixed-cost lerp, and an approximate SIMD version
 * would change pixels. (The blend's real cost is the rasterizer, not
 * the inner loop.)
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

static const char *simd_name = "scalar";

const char *fdk_cpu_features(void)
{
    return simd_name;
}

/* ------------------------------------------------------------ scalar --- */

void fdk__fill_span_scalar(fdk_color *dst, fdk_color c, int n)
{
    for (int i = 0; i < n; i++)
        dst[i] = c;
}

/* ------------------------------------------------------- x86-64 SSE2 --- */

#if defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>

__attribute__((target("sse2")))
static void fill_span_sse2(fdk_color *dst, fdk_color c, int n)
{
    __m128i v = _mm_set1_epi32((int)c);
    while (n >= 4) {
        _mm_storeu_si128((__m128i *)dst, v);
        dst += 4;
        n -= 4;
    }
    while (n--)
        *dst++ = c;
}

/* compiled everywhere, entered only when the CPU has AVX2 */
__attribute__((target("avx2")))
static void fill_span_avx2(fdk_color *dst, fdk_color c, int n)
{
    __m256i v = _mm256_set1_epi32((int)c);
    while (n >= 8) {
        _mm256_storeu_si256((__m256i *)dst, v);
        dst += 8;
        n -= 8;
    }
    fill_span_sse2(dst, c, n);
}
#endif /* x86 */

/* ------------------------------------------------------------ NEON --- */

#if defined(__aarch64__)
#include <arm_neon.h>

static void fill_span_neon(fdk_color *dst, fdk_color c, int n)
{
    uint32x4_t v = vdupq_n_u32(c);
    while (n >= 4) {
        vst1q_u32(dst, v);
        dst += 4;
        n -= 4;
    }
    while (n--)
        *dst++ = c;
}
#endif

/* --------------------------------------------------------- dispatch --- */

typedef void (*fill_fn)(fdk_color *, fdk_color, int);

/* the scalar kernel until fdk_init dispatches: canvases work without
 * fdk_init (offscreen use, tests) */
static fill_fn fill_dispatch = fdk__fill_span_scalar;

void fdk__fill_span(fdk_color *dst, fdk_color c, int n)
{
    fill_dispatch(dst, c, n);
}

void fdk__simd_init(void)
{
    fill_dispatch = fdk__fill_span_scalar;
#if defined(__x86_64__) || defined(__i386__)
    fill_dispatch = fill_span_sse2; /* SSE2 is x86-64 baseline */
    simd_name = "sse2";
    if (__builtin_cpu_supports("avx2")) {
        fill_dispatch = fill_span_avx2;
        simd_name = "avx2";
    }
#elif defined(__aarch64__)
    fill_dispatch = fill_span_neon;
    simd_name = "neon";
#endif

    /* FDK_SIMD pins one (tests; a name that is not built stays scalar) */
    const char *pin = getenv("FDK_SIMD");
    if (pin && *pin) {
        if (strcmp(pin, "scalar") == 0) {
            fill_dispatch = fdk__fill_span_scalar;
            simd_name = "scalar";
        }
#if defined(__x86_64__) || defined(__i386__)
        else if (strcmp(pin, "sse2") == 0) {
            fill_dispatch = fill_span_sse2;
            simd_name = "sse2";
        }
        else if (strcmp(pin, "avx2") == 0 &&
                 __builtin_cpu_supports("avx2")) {
            fill_dispatch = fill_span_avx2;
            simd_name = "avx2";
        }
#elif defined(__aarch64__)
        else if (strcmp(pin, "neon") == 0) {
            fill_dispatch = fill_span_neon;
            simd_name = "neon";
        }
#endif
    }
}

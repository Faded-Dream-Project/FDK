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
 * Bit-exactness: the fill stores the color as-is; the gradient span
 * runs the scalar kernel's double operations four lanes at a time. The glyph blend
 * stays scalar on purpose — its non-premultiplied source-over over
 * translucent destinations is a per-pixel formula with a data-dependent
 * division, not a fixed-cost lerp, and an approximate SIMD version
 * would change pixels. (The blend's real cost is the rasterizer, not
 * the inner loop.)
 */
#include "fdk_internal.h"

#include <math.h>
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

void fdk__gradient_span_scalar(fdk_color *dst, int n, int x, int y, const fdk_grad_kernel *k)
{
    double v = y + .5 - k->y0;
    for (int i = 0; i < n; i++, x++) {
        double u = x + .5 - k->x0;
        double t = k->radial ? sqrt((u * u + v * v) / k->length2) : (u * k->dx + v * k->dy) / k->length2;
        t = fmin(1, fmax(0, t));
        fdk_color c = 0xFF000000u;
        for (int ch = 0; ch < 3; ch++) {
            double w = k->lf[ch] * (1 - t) + k->lt[ch] * t;
            c |= (unsigned)k->srgb[(unsigned)(4096 * w + .5)] << (16 - 8 * ch);
        }
        dst[i] = c;
    }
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

/* The gradient span, four pixels at a time: every operation of the scalar
 * kernel on four lanes (the divide and the square root are exact in
 * every form), the table read as a dword at the index and masked to its
 * low byte. */
__attribute__((target("avx2")))
static void gradient_span_avx2(fdk_color *dst, int n, int x, int y, const fdk_grad_kernel *k)
{
    const __m256d half = _mm256_set1_pd(.5), one = _mm256_set1_pd(1.0), zero = _mm256_set1_pd(0.0);
    const __m256d scale = _mm256_set1_pd(4096.0), x0 = _mm256_set1_pd(k->x0);
    const __m256d dx = _mm256_set1_pd(k->dx), dy = _mm256_set1_pd(k->dy), len2 = _mm256_set1_pd(k->length2);
    const __m256d v = _mm256_sub_pd(_mm256_set1_pd(y + .5), _mm256_set1_pd(k->y0));
    const __m256d vdy = _mm256_mul_pd(v, dy), v2 = _mm256_mul_pd(v, v);
    const __m128i mask = _mm_set1_epi32(255);
    while (n >= 4) {
        __m256d u = _mm256_sub_pd(_mm256_add_pd(_mm256_cvtepi32_pd(_mm_setr_epi32(x, x + 1, x + 2, x + 3)), half), x0);
        __m256d num = k->radial ? _mm256_add_pd(_mm256_mul_pd(u, u), v2)
                                : _mm256_add_pd(_mm256_mul_pd(u, dx), vdy);
        __m256d t = _mm256_div_pd(num, len2);
        if (k->radial)
            t = _mm256_sqrt_pd(t);
        t = _mm256_min_pd(_mm256_max_pd(t, zero), one);
        const __m256d one_t = _mm256_sub_pd(one, t);
        __m128i c = _mm_set1_epi32((int)0xFF000000u);
        for (int ch = 0; ch < 3; ch++) {
            __m256d w = _mm256_add_pd(_mm256_mul_pd(_mm256_set1_pd(k->lf[ch]), one_t),
                                      _mm256_mul_pd(_mm256_set1_pd(k->lt[ch]), t));
            __m128i level = _mm256_cvttpd_epi32(_mm256_add_pd(_mm256_mul_pd(w, scale), half));
            __m128i val = _mm_and_si128(_mm_i32gather_epi32((const int *)k->srgb, level, 1), mask);
            c = _mm_or_si128(c, _mm_slli_epi32(val, 16 - 8 * ch));
        }
        _mm_storeu_si128((__m128i *)dst, c);
        dst += 4;
        x += 4;
        n -= 4;
    }
    fdk__gradient_span_scalar(dst, n, x, y, k);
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

typedef void (*gradient_fn)(fdk_color *, int, int, int, const fdk_grad_kernel *);
static gradient_fn gradient_dispatch = fdk__gradient_span_scalar;

void fdk__gradient_span(fdk_color *dst, int n, int x, int y, const fdk_grad_kernel *k)
{
    gradient_dispatch(dst, n, x, y, k);
}

void fdk__simd_init(void)
{
    fill_dispatch = fdk__fill_span_scalar;
    gradient_dispatch = fdk__gradient_span_scalar;
#if defined(__x86_64__) || defined(__i386__)
    fill_dispatch = fill_span_sse2; /* SSE2 is x86-64 baseline */
    simd_name = "sse2";
    if (__builtin_cpu_supports("avx2")) {
        fill_dispatch = fill_span_avx2;
        gradient_dispatch = gradient_span_avx2;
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
            gradient_dispatch = fdk__gradient_span_scalar;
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
            gradient_dispatch = gradient_span_avx2;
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

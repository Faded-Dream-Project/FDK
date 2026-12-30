/*
 * perf_canvas — the immediate-mode canvas under representative
 * workloads, measured reproducibly: small opaque and translucent
 * rectangles, a blend mode, clipping, a long path fill, a stroke,
 * repeated geometry, a text run (glyph cache warm), a scaled image, a
 * gradient, a shadow, a layer with opacity and the damage bookkeeping.
 * Every workload runs on a fresh 800x600 canvas with a fixed seed, one
 * warm-up pass and N measured passes; the median and the minimum are
 * printed. No window is needed.
 *
 * Prints lines of the form
 *   perf: canvas <workload> passes=<n> median=<ms> ms min=<ms> ms <rate>
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <time.h>

#define W 800
#define H 600
#define PASSES 5

static uint32_t seed = 0x9e3779b9u;
static uint32_t rnd(void)
{
    seed = seed * 1664525u + 1013904223u;
    return seed;
}

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static fdk_font *font16;
static fdk_image photo;

static void make_photo(void)
{
    photo.w = 256;
    photo.h = 256;
    photo.pixels = malloc(256 * 256 * sizeof *photo.pixels);
    for (int i = 0; i < 256 * 256; i++)
        photo.pixels[i] = 0xff000000u | (uint32_t)((i * 7) & 0xff) << 16 |
                          (uint32_t)((i * 13) & 0xff) << 8 | (uint32_t)((i * 3) & 0xff);
}

static void workload(const char *name, void (*draw)(fdk_canvas *), double pixels)
{
    fdk_canvas *cv = fdk_canvas_create(W, H);
    if (!cv) {
        printf("perf: canvas %s FAILED: %s\n", name, fdk_last_error());
        return;
    }
    seed = 0x9e3779b9u;
    draw(cv); /* warm-up: caches, tables */
    double times[PASSES];
    for (int p = 0; p < PASSES; p++) {
        seed = 0x9e3779b9u;
        fdk_canvas_clear(cv, 0xff202030u);
        double t0 = now_ms();
        draw(cv);
        times[p] = now_ms() - t0;
    }
    for (int i = 1; i < PASSES; i++) { /* insertion sort */
        double v = times[i];
        int j = i;
        while (j > 0 && times[j - 1] > v) {
            times[j] = times[j - 1];
            j--;
        }
        times[j] = v;
    }
    double med = times[PASSES / 2], mn = times[0];
    printf("perf: canvas %s passes=%d median=%.3f ms min=%.3f ms %.1f Mpx/s damage=%d\n",
           name, PASSES, med, mn, pixels / (med * 1000.0), fdk_canvas_damage_count(cv));
    fdk_canvas_destroy(cv);
}

#define N_RECTS 20000

static void rects_opaque(fdk_canvas *cv)
{
    for (int i = 0; i < N_RECTS; i++)
        fdk_canvas_fill_rect(cv, (int)(rnd() % (W - 8)), (int)(rnd() % (H - 8)), 8, 8,
                             0xff3060c0u);
}

static void rects_alpha(fdk_canvas *cv)
{
    for (int i = 0; i < N_RECTS; i++)
        fdk_canvas_fill_rect(cv, (int)(rnd() % (W - 8)), (int)(rnd() % (H - 8)), 8, 8,
                             0x803060c0u);
}

static void rects_blend(fdk_canvas *cv)
{
    fdk_canvas_set_blend(cv, FDK_BLEND_MULTIPLY);
    for (int i = 0; i < N_RECTS; i++)
        fdk_canvas_fill_rect(cv, (int)(rnd() % (W - 8)), (int)(rnd() % (H - 8)), 8, 8,
                             0xff3060c0u);
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
}

static void rects_clipped(fdk_canvas *cv)
{
    fdk_canvas_set_clip(cv, 300, 200, 200, 200);
    for (int i = 0; i < N_RECTS; i++)
        fdk_canvas_fill_rect(cv, (int)(rnd() % (W - 8)), (int)(rnd() % (H - 8)), 8, 8,
                             0xff3060c0u);
}

static void big_rects(fdk_canvas *cv)
{
    for (int i = 0; i < 200; i++)
        fdk_canvas_fill_rect(cv, 0, 0, W, H, i & 1 ? 0xff3060c0u : 0xff203040u);
}

static void path_fill(fdk_canvas *cv)
{
    fdk_path *p = fdk_path_create();
    /* a star polygon of 2,000 points over most of the canvas */
    for (int i = 0; i < 2000; i++) {
        double a = i * 3.14159265358979 * 2 / 2000;
        double r = i & 1 ? 180.0 : 290.0;
        double x = 400 + r * cos(a), y = 300 + r * sin(a);
        if (i == 0)
            fdk_path_move_to(p, x, y);
        else
            fdk_path_line_to(p, x, y);
    }
    fdk_path_close(p);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffe05030u);
    fdk_path_destroy(p);
}

static void stroke(fdk_canvas *cv)
{
    fdk_path *p = fdk_path_create();
    /* a wave of 500 segments across the canvas */
    for (int i = 0; i <= 500; i++) {
        double x = i * (W - 1) / 500.0, y = 300 + 120 * sin(i * 0.21);
        if (i == 0)
            fdk_path_move_to(p, x, y);
        else
            fdk_path_line_to(p, x, y);
    }
    fdk_stroke_style st = { .width = 3.0, .join = FDK_JOIN_ROUND, .cap = FDK_CAP_ROUND,
                            .miter_limit = 4.0 };
    fdk_canvas_stroke_path(cv, p, &st, 0xff40c060u);
    fdk_path_destroy(p);
}

static void repeated(fdk_canvas *cv)
{
    /* the same rounded box drawn 2,000 times at different places */
    for (int i = 0; i < 2000; i++) {
        fdk_round_box b = { .x = (double)(rnd() % (W - 40)), .y = (double)(rnd() % (H - 24)),
                            .w = 40, .h = 24, .radius = { 6, 6, 6, 6 } };
        fdk_canvas_paint_box(cv, b, 0, i & 1 ? 0xffd0d0e0u : 0xff6070a0u);
    }
}

static void text(fdk_canvas *cv)
{
    static const char *words[] = { "the ", "quick ", "brown ", "fox ", "jumps ", "over ",
                                   "lazy ", "dogs ", "while ", "FDK ", "draws ", "text " };
    char line[256];
    size_t n = 0;
    for (int i = 0; n < 200; i++)
        n += (size_t)snprintf(line + n, sizeof line - n, "%s", words[i % 12]);
    for (int row = 0; row < 20; row++)
        for (int col = 0; col < 5; col++)
            fdk_canvas_draw_text(cv, font16, 10 + col * 150, 20 + row * 28, line, -1,
                                 0xfff0f0f0u);
}

static void image_scaled(fdk_canvas *cv)
{
    for (int i = 0; i < 20; i++)
        fdk_canvas_draw_image_scaled(cv, &photo, 100 + (i % 4) * 20, 60 + (i / 4) * 20, 400, 400);
}

static void gradient(fdk_canvas *cv)
{
    for (int i = 0; i < 20; i++) {
        fdk_round_box b = { .x = 20, .y = 20, .w = 760, .h = 560, .radius = { 20, 20, 20, 20 } };
        fdk_gradient g = { .x0 = 20, .y0 = 20, .x1 = 780, .y1 = 580, .from = 0xff3050a0u,
                           .to = 0xfff0d060u, .radial = false };
        fdk_canvas_gradient(cv, b, g);
    }
}

static void shadow(fdk_canvas *cv)
{
    for (int i = 0; i < 5; i++) {
        fdk_round_box b = { .x = 100, .y = 100, .w = 600, .h = 400, .radius = { 24, 24, 24, 24 } };
        fdk_canvas_shadow(cv, b, 0, 8, 16, false, 0x80000000u);
    }
}

/* a group faded as a unit: drawn at full opacity inside the layer, the
 * opacity applied when the layer lands */
static void layer(fdk_canvas *cv)
{
    for (int i = 0; i < 20; i++) {
        fdk_canvas_push_layer(cv, 50, 50, 700, 500);
        for (int k = 0; k < 50; k++)
            fdk_canvas_fill_rect(cv, 60 + k * 12, 60 + k * 8, 200, 120, 0xffe04040u);
        fdk_composite how = { FDK_BLEND_SOURCE_OVER, 0.5, NULL, FDK_MASK_ALPHA, 0, 0 };
        fdk_canvas_pop_layer_ex(cv, &how);
    }
}

/* every rectangle drawn at half opacity (no layer) */
static void rects_opacity(fdk_canvas *cv)
{
    fdk_canvas_set_opacity(cv, 0.5);
    for (int i = 0; i < N_RECTS; i++)
        fdk_canvas_fill_rect(cv, (int)(rnd() % (W - 8)), (int)(rnd() % (H - 8)), 8, 8,
                             0xff3060c0u);
    fdk_canvas_set_opacity(cv, 1.0);
}

int main(void)
{
    /* a session selects the SIMD kernels (fdk_init dispatches them);
     * without a display the canvas still draws, with the scalar fill */
    bool session = fdk_init(FDK_PLATFORM_AUTO) == 0;
    font16 = fdk_font_load_default(16);
    if (!font16) {
        printf("perf: canvas no font: %s\n", fdk_last_error());
        return 1;
    }
    make_photo();
    printf("perf: canvas %dx%d, %d passes after one warm-up, simd=%s, build=%s\n", W, H, PASSES,
           session ? fdk_cpu_features() : "scalar (no session)",
#ifdef __OPTIMIZE__
           "optimized"
#else
           "unoptimized"
#endif
    );
    workload("rects_opaque", rects_opaque, N_RECTS * 64.0);
    workload("rects_alpha", rects_alpha, N_RECTS * 64.0);
    workload("rects_blend_multiply", rects_blend, N_RECTS * 64.0);
    workload("rects_clipped", rects_clipped, N_RECTS * 64.0);
    workload("big_rects", big_rects, 200.0 * W * H);
    workload("path_fill_2000pts", path_fill, W * H);
    workload("stroke_500segs", stroke, 500.0 * 3 * 2);
    workload("repeated_round_boxes", repeated, 2000.0 * 40 * 24);
    workload("text_100runs", text, 100.0 * 200 * 16 * 8);
    workload("image_scaled", image_scaled, 20.0 * 400 * 400);
    workload("gradient_round_box", gradient, 20.0 * W * H);
    workload("shadow_blur16", shadow, 5.0 * 700 * 500);
    workload("layer_opacity", layer, 20.0 * 700 * 500);
    workload("rects_opacity_half", rects_opacity, N_RECTS * 64.0);
    fdk_font_destroy(font16);
    free(photo.pixels);
    if (session)
        fdk_shutdown();
    return 0;
}

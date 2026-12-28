/*
 * composite_regression — pixel checks for canvas compositing: blend
 * modes and opacity as drawing state (including the opaque fast paths
 * and text), compositing layers with independent state, nested layers,
 * alpha and luminance masks, path mask groups and standalone blur.
 */
#include <fdk/fdk.h>
#include "../src/fdk_internal.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static fdk_color px(const fdk_canvas *cv, int x, int y)
{
    return fdk_canvas_pixels((fdk_canvas *)cv)[y * fdk_canvas_stride(cv) + x];
}

static bool lit(const fdk_canvas *cv, int x, int y)
{
    return (px(cv, x, y) & 0xff000000u) != 0;
}

static long count_alpha(const fdk_canvas *cv)
{
    long n = 0;
    for (int y = 0; y < fdk_canvas_height(cv); y++)
        for (int x = 0; x < fdk_canvas_width(cv); x++)
            n += (px(cv, x, y) >> 24) != 0;
    return n;
}

static bool same_pixels(const fdk_canvas *a, const fdk_canvas *b)
{
    return fdk_canvas_width(a) == fdk_canvas_width(b) &&
           fdk_canvas_height(a) == fdk_canvas_height(b) &&
           memcmp(fdk_canvas_pixels((fdk_canvas *)a),
                  fdk_canvas_pixels((fdk_canvas *)b),
                  (size_t)fdk_canvas_stride(a) * fdk_canvas_height(a) * 4) == 0;
}

static void rect_path(fdk_path *p, double x, double y, double w, double h)
{
    assert(fdk_path_move_to(p, x, y));
    assert(fdk_path_line_to(p, x + w, y));
    assert(fdk_path_line_to(p, x + w, y + h));
    assert(fdk_path_line_to(p, x, y + h));
    assert(fdk_path_close(p));
}

static bool near(fdk_color c, unsigned r, unsigned g, unsigned b, unsigned a,
                 unsigned tol)
{
    unsigned v[4] = { fdk_color_r(c), fdk_color_g(c), fdk_color_b(c),
                      fdk_color_a(c) };
    unsigned want[4] = { r, g, b, a };
    for (int i = 0; i < 4; i++) {
        unsigned d = v[i] > want[i] ? v[i] - want[i] : want[i] - v[i];
        if (d > tol)
            return false;
    }
    return true;
}

#define WHITE 0xffffffff
#define BLACK 0xff000000
#define RED   0xffff0000
#define GREEN 0xff00ff00
#define BLUE  0xff0000ff
#define GREY  0xff808080
#define YELLOWISH 0xffffff00

static bool close_pixels(const fdk_canvas *a, const fdk_canvas *b, unsigned tol)
{
    for (int y = 0; y < fdk_canvas_height(a); y++)
        for (int x = 0; x < fdk_canvas_width(a); x++) {
            fdk_color ca = px(a, x, y), cb = px(b, x, y);
            for (int shift = 0; shift <= 24; shift += 8) {
                unsigned da = (ca >> shift) & 0xff, db = (cb >> shift) & 0xff;
                unsigned d = da > db ? da - db : db - da;
                if (d > tol)
                    return false;
            }
        }
    return true;
}

/* every primitive writes through the blend state, including the ones
 * with opaque fast paths; a backdrop is painted, one mode draws a
 * foreground over it and the result is checked at the centre */
static void test_blend_modes(void)
{
    struct {
        fdk_blend_mode mode;
        fdk_color dst, src, want;
        unsigned tol;
    } cases[] = {
        { FDK_BLEND_SOURCE_OVER, RED, BLUE, BLUE, 0 },
        { FDK_BLEND_SOURCE, RED, BLUE, BLUE, 0 },
        { FDK_BLEND_DESTINATION, RED, BLUE, RED, 0 },
        { FDK_BLEND_CLEAR, RED, BLUE, 0, 0 },
        { FDK_BLEND_MULTIPLY, RED, WHITE, RED, 0 },   /* white is neutral */
        { FDK_BLEND_MULTIPLY, RED, BLACK, BLACK, 0 },
        { FDK_BLEND_MULTIPLY, RED, BLUE, BLACK, 0 },  /* r*b has no channel */
        { FDK_BLEND_MULTIPLY, GREY, GREY, 0xff404040, 1 },
        { FDK_BLEND_SCREEN, RED, BLACK, RED, 0 },
        { FDK_BLEND_SCREEN, RED, WHITE, WHITE, 0 },
        { FDK_BLEND_SCREEN, GREY, GREY, 0xffc0c0c0, 1 },
        { FDK_BLEND_DARKEN, RED, GREEN, BLACK, 0 },   /* min per channel */
        { FDK_BLEND_DARKEN, RED, RED, RED, 0 },
        { FDK_BLEND_LIGHTEN, RED, GREEN, YELLOWISH, 0 },
        { FDK_BLEND_DIFFERENCE, RED, RED, BLACK, 0 },
        { FDK_BLEND_DIFFERENCE, RED, BLACK, RED, 0 },
        { FDK_BLEND_EXCLUSION, GREY, GREY, 0xff808080, 1 },
        { FDK_BLEND_EXCLUSION, RED, BLACK, RED, 0 },
        { FDK_BLEND_PLUS, RED, GREEN, YELLOWISH, 0 },
        { FDK_BLEND_PLUS, RED, RED, RED, 0 },          /* clamped */
        { FDK_BLEND_DESTINATION_OVER, RED, BLUE, RED, 0 },
        { FDK_BLEND_XOR, RED, BLUE, 0, 0 },            /* both opaque: nothing */
        { FDK_BLEND_DESTINATION_IN, RED, BLUE, RED, 0 },
        { FDK_BLEND_SOURCE_IN, RED, BLUE, BLUE, 0 },
        { FDK_BLEND_DESTINATION_OUT, RED, BLUE, 0, 0 },
        { FDK_BLEND_SOURCE_OUT, RED, BLUE, 0, 0 },
        { FDK_BLEND_SOURCE_ATOP, RED, BLUE, BLUE, 0 },
        { FDK_BLEND_DESTINATION_ATOP, RED, BLUE, RED, 0 },
        { FDK_BLEND_OVERLAY, GREY, GREY, GREY, 1 },
        { FDK_BLEND_HARD_LIGHT, GREY, GREY, GREY, 1 },
        { FDK_BLEND_SOFT_LIGHT, GREY, GREY, GREY, 1 },
        { FDK_BLEND_COLOR_DODGE, BLACK, WHITE, BLACK, 0 },
        { FDK_BLEND_COLOR_BURN, WHITE, BLACK, WHITE, 0 },
        /* the non-separable modes: the backdrop keeps its hue and
         * saturation and takes the source's luminance (0.11 for blue)
         * or its colour and the backdrop's luminance (0.3 for red) */
        { FDK_BLEND_LUMINOSITY, RED, BLUE, 0xff5e0000, 3 },
        { FDK_BLEND_COLOR, RED, BLUE, 0xff3636ff, 3 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        fdk_canvas *cv = fdk_canvas_create(8, 8);
        fdk_canvas_clear(cv, 0xff000000); /* opaque backdrop */
        fdk_canvas_fill_rect(cv, 0, 0, 8, 8, cases[i].dst);
        assert(fdk_canvas_set_blend(cv, cases[i].mode));
        fdk_canvas_fill_rect(cv, 0, 0, 8, 8, cases[i].src);
        if (!near(px(cv, 4, 4), fdk_color_r(cases[i].want),
                  fdk_color_g(cases[i].want), fdk_color_b(cases[i].want),
                  fdk_color_a(cases[i].want), cases[i].tol)) {
            fprintf(stderr, "case %zu: got %08x want %08x\n", i, px(cv, 4, 4),
                    cases[i].want);
            assert(0);
        }
        /* the path engine writes through the same state (the backdrop
         * is painted in the default mode: clear() blends too) */
        assert(fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER));
        fdk_canvas_clear(cv, 0xff000000);
        fdk_canvas_fill_rect(cv, 0, 0, 8, 8, cases[i].dst);
        assert(fdk_canvas_set_blend(cv, cases[i].mode));
        fdk_path *p = fdk_path_create();
        rect_path(p, 0, 0, 8, 8);
        fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, cases[i].src);
        assert(near(px(cv, 4, 4), fdk_color_r(cases[i].want),
                    fdk_color_g(cases[i].want), fdk_color_b(cases[i].want),
                    fdk_color_a(cases[i].want), cases[i].tol));
        fdk_path_destroy(p);
        fdk_canvas_destroy(cv);
    }
    /* saturation: the backdrop GREY takes the source RED's saturation
     * at its own luminance (clipped to it); hue: the backdrop's zero
     * saturation wins, so grey stays grey */
    fdk_canvas *cv = fdk_canvas_create(8, 8);
    fdk_canvas_clear(cv, 0xff000000);
    fdk_canvas_fill_rect(cv, 0, 0, 8, 8, GREY);
    assert(fdk_canvas_set_blend(cv, FDK_BLEND_SATURATION));
    fdk_canvas_fill_rect(cv, 0, 0, 8, 8, RED);
    fdk_color c = px(cv, 4, 4);
    unsigned mx = fmax(fdk_color_r(c), fmax(fdk_color_g(c), fdk_color_b(c)));
    unsigned mn = fmin(fdk_color_r(c), fmin(fdk_color_g(c), fdk_color_b(c)));
    assert(mx - mn > 100);
    assert(fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER));
    fdk_canvas_fill_rect(cv, 0, 0, 8, 8, GREY);
    assert(fdk_canvas_set_blend(cv, FDK_BLEND_HUE));
    fdk_canvas_fill_rect(cv, 0, 0, 8, 8, RED);
    assert(px(cv, 4, 4) == GREY);
    fdk_canvas_destroy(cv);
}

static void test_opacity(void)
{
    fdk_canvas *cv = fdk_canvas_create(8, 8);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_set_opacity(cv, 0.5));
    assert(fdk_canvas_get_opacity(cv) == 0.5);
    fdk_canvas_fill_rect(cv, 0, 0, 8, 8, RED);
    assert(near(px(cv, 4, 4), 255, 0, 0, 128, 1));
    /* over white: the half-transparent red makes pink */
    fdk_canvas *w = fdk_canvas_create(8, 8);
    fdk_canvas_clear(w, 0xffffffff);
    assert(fdk_canvas_set_opacity(w, 0.5));
    fdk_canvas_fill_rect(w, 0, 0, 8, 8, RED);
    assert(near(px(w, 4, 4), 255, 128, 128, 255, 1));
    /* opacity zero draws nothing (the primitive still reports its
     * bounds as damage, like every primitive) */
    fdk_canvas_set_opacity(w, 0);
    fdk_canvas_fill_rect(w, 0, 0, 8, 8, BLUE);
    assert(px(w, 4, 4) == px(w, 0, 0));
    /* clamping and validation */
    assert(fdk_canvas_set_opacity(w, 7));
    assert(fdk_canvas_get_opacity(w) == 1);
    assert(fdk_canvas_set_opacity(w, -3));
    assert(fdk_canvas_get_opacity(w) == 0);
    assert(!fdk_canvas_set_opacity(w, NAN));
    assert(fdk_last_error() && fdk_last_error()[0]);
    assert(!fdk_canvas_set_blend(w, (fdk_blend_mode)999));
    assert(fdk_canvas_get_blend(w) == FDK_BLEND_SOURCE_OVER);
    assert(!fdk_canvas_set_blend(NULL, FDK_BLEND_MULTIPLY));
    assert(!fdk_canvas_set_opacity(NULL, 1));
    assert(fdk_canvas_get_blend(NULL) == FDK_BLEND_SOURCE_OVER);
    assert(fdk_canvas_get_opacity(NULL) == 1);
    /* the state is saved and restored */
    assert(fdk_canvas_set_blend(w, FDK_BLEND_MULTIPLY));
    assert(fdk_canvas_set_opacity(w, 0.25));
    assert(fdk_canvas_save(w));
    assert(fdk_canvas_set_blend(w, FDK_BLEND_SCREEN));
    assert(fdk_canvas_set_opacity(w, 1));
    assert(fdk_canvas_restore(w));
    assert(fdk_canvas_get_blend(w) == FDK_BLEND_MULTIPLY);
    assert(fdk_canvas_get_opacity(w) == 0.25);
    /* a canvas starts in the default state */
    fdk_canvas *fresh = fdk_canvas_create(4, 4);
    assert(fdk_canvas_get_blend(fresh) == FDK_BLEND_SOURCE_OVER);
    assert(fdk_canvas_get_opacity(fresh) == 1);
    fdk_canvas_destroy(fresh);
    fdk_canvas_destroy(cv);
    fdk_canvas_destroy(w);
}

/* text, gradients and shadows honour the state too */
static void test_blend_other_primitives(void)
{
    fdk_canvas *cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_gradient(cv, (fdk_round_box){ 0, 0, 64, 64, { 0 } },
                        (fdk_gradient){ 0, 0, 64, 0, WHITE, BLACK, false });
    /* multiply with a gradient over white equals the gradient itself */
    fdk_canvas *ref = fdk_canvas_create(64, 64);
    fdk_canvas_clear(ref, 0xffffffff);
    fdk_canvas_gradient(ref, (fdk_round_box){ 0, 0, 64, 64, { 0 } },
                        (fdk_gradient){ 0, 0, 64, 0, WHITE, BLACK, false });
    fdk_canvas_clear(cv, 0xffffffff);
    assert(fdk_canvas_set_blend(cv, FDK_BLEND_MULTIPLY));
    fdk_canvas_gradient(cv, (fdk_round_box){ 0, 0, 64, 64, { 0 } },
                        (fdk_gradient){ 0, 0, 64, 0, WHITE, BLACK, false });
    assert(close_pixels(cv, ref, 2));
    /* a shadow at half opacity over nothing is half as strong */
    fdk_canvas *a = fdk_canvas_create(64, 64);
    fdk_canvas *b = fdk_canvas_create(64, 64);
    fdk_canvas_clear(a, 0);
    fdk_canvas_clear(b, 0);
    fdk_round_box box = { 10, 10, 20, 20, { 4, 4, 4, 4 } };
    assert(fdk_canvas_shadow(a, box, 0, 0, 4, false, 0xff000000));
    assert(fdk_canvas_set_opacity(b, 0.5));
    assert(fdk_canvas_shadow(b, box, 0, 0, 4, false, 0xff000000));
    assert(fdk_color_a(px(b, 8, 20)) * 2 >= fdk_color_a(px(a, 8, 20)) - 2);

    fdk_font *font = fdk_font_load_default(20);
    if (font) {
        /* text at opacity 0 changes nothing; with CLEAR it erases */
        fdk_canvas *t = fdk_canvas_create(64, 64);
        fdk_canvas_clear(t, 0xffffffff);
        assert(fdk_canvas_set_opacity(t, 0));
        fdk_canvas_draw_text(t, font, 5, 40, "FDK", -1, BLACK);
        assert(px(t, 30, 30) == 0xffffffff);
        assert(fdk_canvas_set_opacity(t, 1));
        assert(fdk_canvas_set_blend(t, FDK_BLEND_CLEAR));
        fdk_canvas_draw_text(t, font, 5, 40, "FDK", -1, BLACK);
        long holes = 0;
        for (int i = 0; i < 64 * 64; i++)
            holes += fdk_canvas_pixels(t)[i] != 0xffffffff;
        assert(holes > 100);
        /* multiply text over a light backdrop keeps the backdrop's
         * light where the glyphs are white */
        fdk_canvas_destroy(t);
        t = fdk_canvas_create(64, 64);
        fdk_canvas_clear(t, 0xffffffff);
        assert(fdk_canvas_set_blend(t, FDK_BLEND_MULTIPLY));
        fdk_canvas_draw_text(t, font, 5, 40, "FDK", -1, WHITE);
        for (int i = 0; i < 64 * 64; i++)
            assert(fdk_canvas_pixels(t)[i] == 0xffffffff);
        fdk_font_destroy(font);
        fdk_canvas_destroy(t);
    }
    fdk_canvas_destroy(cv);
    fdk_canvas_destroy(ref);
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);
}

static void test_layers(void)
{
    /* a layer composited with the defaults equals drawing directly */
    fdk_canvas *direct = fdk_canvas_create(32, 32);
    fdk_canvas *layered = fdk_canvas_create(32, 32);
    fdk_canvas_clear(direct, 0xff202020);
    fdk_canvas_clear(layered, 0xff202020);
    fdk_canvas_fill_rect(direct, 4, 4, 12, 8, 0x80ff0000);
    fdk_canvas_fill_circle(direct, 20, 16, 6, 0xff00ff00);
    assert(fdk_canvas_push_layer(layered, 0, 0, 32, 32));
    assert(fdk_canvas_layer_depth(layered) == 1);
    fdk_canvas_fill_rect(layered, 4, 4, 12, 8, 0x80ff0000);
    fdk_canvas_fill_circle(layered, 20, 16, 6, 0xff00ff00);
    assert(fdk_canvas_pop_layer(layered));
    assert(fdk_canvas_layer_depth(layered) == 0);
    assert(same_pixels(direct, layered));

    /* the state inside a layer is independent: changes stay inside */
    assert(fdk_canvas_push_layer(layered, 0, 0, 0, 0));
    assert(fdk_canvas_get_blend(layered) == FDK_BLEND_SOURCE_OVER);
    assert(fdk_canvas_get_opacity(layered) == 1);
    assert(fdk_canvas_set_blend(layered, FDK_BLEND_MULTIPLY));
    assert(fdk_canvas_set_opacity(layered, 0.3));
    assert(fdk_canvas_translate(layered, 5, 5));
    fdk_canvas_set_clip(layered, 1, 1, 2, 2);
    assert(fdk_canvas_pop_layer(layered));
    assert(fdk_canvas_get_blend(layered) == FDK_BLEND_SOURCE_OVER);
    assert(fdk_canvas_get_opacity(layered) == 1);
    assert(fdk_matrix_is_identity(fdk_canvas_get_matrix(layered)));
    int cx, cy, cw, ch;
    fdk_canvas_get_clip(layered, &cx, &cy, &cw, &ch);
    assert(cx == 0 && cy == 0 && cw == 32 && ch == 32);

    /* the push saves the outer state and the layer inherits it */
    assert(fdk_canvas_set_blend(layered, FDK_BLEND_SCREEN));
    assert(fdk_canvas_set_opacity(layered, 0.5));
    assert(fdk_canvas_save(layered));
    assert(fdk_canvas_push_layer(layered, 0, 0, 0, 0));
    assert(fdk_canvas_get_blend(layered) == FDK_BLEND_SOURCE_OVER);
    assert(fdk_canvas_pop_layer(layered));
    assert(fdk_canvas_get_blend(layered) == FDK_BLEND_SCREEN);
    assert(fdk_canvas_get_opacity(layered) == 0.5);
    assert(fdk_canvas_restore(layered));
    assert(fdk_canvas_get_blend(layered) == FDK_BLEND_SCREEN); /* the save */
    assert(fdk_canvas_set_blend(layered, FDK_BLEND_SOURCE_OVER));
    assert(fdk_canvas_set_opacity(layered, 1));

    /* the pop composites with the state current at the pop: the layer
     * is drawn, then the mode is chosen before popping */
    fdk_canvas *cv = fdk_canvas_create(16, 16);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_rect(cv, 0, 0, 16, 16, RED);
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    fdk_canvas_fill_rect(cv, 0, 0, 16, 16, BLUE);
    assert(fdk_canvas_set_blend(cv, FDK_BLEND_MULTIPLY));
    assert(fdk_canvas_pop_layer(cv));
    assert(px(cv, 8, 8) == BLACK);
    /* explicit parameters: opacity halves the layer */
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    fdk_canvas_fill_rect(cv, 0, 0, 16, 16, GREEN);
    fdk_composite how = FDK_COMPOSITE_INIT;
    how.opacity = 0.5;
    how.blend = FDK_BLEND_SOURCE_OVER;
    assert(fdk_canvas_pop_layer_ex(cv, &how));
    assert(near(px(cv, 8, 8), 0, 128, 0, 255, 1));
    /* a bad mode or opacity falls back to the defaults */
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    fdk_canvas_fill_rect(cv, 0, 0, 16, 16, RED);
    how.blend = (fdk_blend_mode)77;
    how.opacity = NAN;
    assert(fdk_canvas_pop_layer_ex(cv, &how));
    assert(px(cv, 8, 8) == RED);

    /* bounds are user coordinates and are transformed: the layer
     * covers device x 10..20 and clips everything drawn into it */
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(32, 32);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_translate(cv, 10, 0));
    assert(fdk_canvas_push_layer(cv, 0, 4, 10, 8));
    fdk_canvas_fill_rect(cv, -100, -100, 200, 200, WHITE);
    assert(fdk_canvas_pop_layer(cv));
    assert(lit(cv, 12, 8) && lit(cv, 19, 11));
    assert(!lit(cv, 9, 8) && !lit(cv, 20, 8) && !lit(cv, 12, 3) && !lit(cv, 12, 12));
    assert(count_alpha(cv) == 10 * 8);
    /* an empty layer (bounds outside the clip) receives nothing and
     * pops cleanly; a clear inside it cannot reach the canvas */
    assert(fdk_canvas_push_layer(cv, 1000, 1000, 5, 5));
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_fill_rect(cv, 0, 0, 1000, 1000, WHITE);
    assert(fdk_canvas_pop_layer(cv));
    assert(count_alpha(cv) == 10 * 8);

    /* nested layers composite inner first, then outer */
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(16, 16);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));   /* outer */
    fdk_canvas_fill_rect(cv, 0, 0, 16, 16, RED);
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));   /* inner */
    fdk_canvas_fill_rect(cv, 0, 0, 8, 8, 0x80ff0000);
    fdk_composite inner = FDK_COMPOSITE_INIT;
    inner.opacity = 0.5;
    assert(fdk_canvas_pop_layer_ex(cv, &inner));
    fdk_composite outer = FDK_COMPOSITE_INIT;
    outer.opacity = 0.5;
    assert(fdk_canvas_pop_layer_ex(cv, &outer));
    /* the left half: red over half-red, then halved */
    assert(near(px(cv, 2, 2), 255, 0, 0, 128, 1));
    assert(near(px(cv, 12, 2), 255, 0, 0, 128, 1));

    /* damage: popping marks the layer rectangle and nothing else */
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(32, 32);
    fdk_canvas_clear(cv, 0);
    fdk_rect taken[8];
    assert(fdk__canvas_take_damage(cv, taken, 8) == 1);
    assert(fdk_canvas_push_layer(cv, 5, 7, 6, 4));
    fdk_canvas_fill_rect(cv, 0, 0, 32, 32, WHITE);
    assert(fdk_canvas_pop_layer(cv)); /* the layer's own damage is dropped */
    int n = fdk__canvas_take_damage(cv, taken, 8);
    assert(n == 1);
    assert(taken[0].x == 5 && taken[0].y == 7 && taken[0].w == 6 && taken[0].h == 4);

    /* balance: nothing to pop, a clip group opened inside the layer,
     * a layer opened inside a clip group, a save restored across a
     * layer, and the nesting limit */
    assert(!fdk_canvas_pop_layer(cv));
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    assert(fdk_canvas_push_clip(cv, (fdk_round_box){ 0, 0, 4, 4, { 0, 0, 0, 0 } }));
    assert(!fdk_canvas_pop_layer(cv));
    assert(fdk_last_error() && fdk_last_error()[0]);
    assert(fdk_canvas_pop_clip(cv));
    assert(fdk_canvas_pop_layer(cv));
    assert(fdk_canvas_push_clip(cv, (fdk_round_box){ 0, 0, 4, 4, { 0, 0, 0, 0 } }));
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    assert(!fdk_canvas_pop_clip(cv));
    assert(fdk_canvas_pop_layer(cv));
    assert(fdk_canvas_pop_clip(cv));
    assert(fdk_canvas_save(cv));
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    assert(!fdk_canvas_restore(cv));
    assert(fdk_canvas_pop_layer(cv));
    assert(fdk_canvas_restore(cv));
    assert(!fdk_canvas_push_layer(NULL, 0, 0, 1, 1));
    assert(!fdk_canvas_push_layer(cv, NAN, 0, 1, 1));
    assert(fdk_canvas_layer_depth(cv) == 0);
    int depth = 0;
    while (fdk_canvas_push_layer(cv, 0, 0, 0, 0))
        depth++;
    assert(depth == 16);
    assert(fdk_last_error() && fdk_last_error()[0]);
    while (fdk_canvas_pop_layer(cv))
        ;
    assert(fdk_canvas_layer_depth(cv) == 0);
    assert(!fdk_canvas_pop_layer(NULL));
    assert(fdk_canvas_layer_depth(NULL) == 0);
    /* a layer inside a clip group is masked by the group at its pop */
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(16, 16);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_push_clip(cv, (fdk_round_box){ 4, 4, 8, 8, { 0, 0, 0, 0 } }));
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    fdk_canvas_fill_rect(cv, 0, 0, 16, 16, WHITE);
    assert(fdk_canvas_pop_layer(cv));
    assert(lit(cv, 8, 8));
    assert(fdk_canvas_pop_clip(cv));
    assert(!lit(cv, 2, 2) && lit(cv, 8, 8));
    fdk_canvas_destroy(cv);
    fdk_canvas_destroy(direct);
    fdk_canvas_destroy(layered);
}

static void test_masks(void)
{
    /* an alpha mask: the left half opaque, the right half clear */
    uint32_t mp[16 * 8];
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 16; x++)
            mp[y * 16 + x] = x < 8 ? 0xffffffff : 0;
    fdk_image mask = { 16, 8, mp };
    fdk_canvas *cv = fdk_canvas_create(16, 8);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    fdk_canvas_fill_rect(cv, 0, 0, 16, 8, RED);
    fdk_composite how = FDK_COMPOSITE_INIT;
    how.mask = &mask;
    assert(fdk_canvas_pop_layer_ex(cv, &how));
    assert(px(cv, 3, 3) == RED && !lit(cv, 12, 3));

    /* a luminance mask: white shows, black hides, grey halves */
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 16; x++)
            mp[y * 16 + x] = x < 5 ? 0xffffffff : x < 11 ? 0xff808080 : 0xff000000;
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(16, 8);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    fdk_canvas_fill_rect(cv, 0, 0, 16, 8, RED);
    how.mask_kind = FDK_MASK_LUMINOSITY;
    assert(fdk_canvas_pop_layer_ex(cv, &how));
    assert(near(px(cv, 2, 3), 255, 0, 0, 255, 1));
    assert(near(px(cv, 8, 3), 255, 0, 0, 128, 1));
    assert(!lit(cv, 14, 3));
    /* the mask's position offsets it: shifted right by 8, the visible
     * half moves with it and the first columns are hidden */
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(16, 8);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    fdk_canvas_fill_rect(cv, 0, 0, 16, 8, RED);
    how.mask_kind = FDK_MASK_ALPHA;
    how.mask_x = 8;
    assert(fdk_canvas_pop_layer_ex(cv, &how));
    assert(!lit(cv, 7, 3) && lit(cv, 9, 3) && !lit(cv, 16, 3));

    /* a path mask group: the group shows through a disc */
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(32, 32);
    fdk_canvas_clear(cv, 0);
    fdk_path *disc = fdk_path_create();
    for (int k = 0; k <= 64; k++) {
        double a = (double)k / 64 * 2 * M_PI;
        double x = 16 + 10 * cos(a), y = 16 + 10 * sin(a);
        if (k == 0)
            assert(fdk_path_move_to(disc, x, y));
        else
            assert(fdk_path_line_to(disc, x, y));
    }
    assert(fdk_path_close(disc));
    assert(fdk_canvas_push_mask(cv, disc, FDK_FILL_NONZERO));
    fdk_canvas_fill_rect(cv, 0, 0, 32, 32, WHITE);
    assert(fdk_canvas_pop_mask(cv));
    assert(lit(cv, 16, 16));
    assert(!lit(cv, 2, 2) && !lit(cv, 30, 30));
    assert(!lit(cv, 16, 2) && !lit(cv, 16, 30));
    assert(lit(cv, 16, 8));
    long n = count_alpha(cv);
    assert(n > 300 && n < 380); /* a disc of radius 10: ~314 pixels plus its AA fringe */
    /* under a quarter turn the mask turns with the drawing */
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(32, 32);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_translate(cv, 16, 16));
    assert(fdk_canvas_rotate(cv, M_PI / 2));
    assert(fdk_canvas_translate(cv, -16, -16));
    assert(fdk_canvas_push_mask(cv, disc, FDK_FILL_NONZERO));
    fdk_canvas_fill_rect(cv, 0, 0, 32, 32, WHITE);
    assert(fdk_canvas_pop_mask(cv));
    assert(lit(cv, 16, 16) && !lit(cv, 2, 2));
    assert(labs(count_alpha(cv) - n) <= 4);
    /* an even-odd rule and a NULL path are handled */
    assert(!fdk_canvas_push_mask(cv, NULL, FDK_FILL_NONZERO));
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(16, 16);
    fdk_canvas_clear(cv, 0);
    fdk_path *two = fdk_path_create();
    rect_path(two, 2, 2, 6, 6);
    rect_path(two, 5, 5, 6, 6);
    assert(fdk_canvas_push_mask(cv, two, FDK_FILL_EVEN_ODD));
    fdk_canvas_fill_rect(cv, 0, 0, 16, 16, WHITE);
    assert(fdk_canvas_pop_mask(cv));
    assert(lit(cv, 3, 3) && lit(cv, 9, 9) && !lit(cv, 6, 6));
    fdk_path_destroy(two);
    fdk_path_destroy(disc);
    fdk_canvas_destroy(cv);
}

static void test_blur(void)
{
    /* a half red, half blue opaque image */
    enum { W = 8, H = 4 };
    uint32_t pixels[W * H];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            pixels[y * W + x] = x < 4 ? RED : BLUE;
    fdk_image img = { W, H, pixels };
    assert(!fdk_image_blur(NULL, 1));
    assert(!fdk_image_blur(&img, 129));
    assert(!fdk_image_blur(&img, -1));
    assert(fdk_image_blur(&img, 0)); /* nothing changes */
    assert(pixels[0] == RED && pixels[W - 1] == BLUE);
    assert(fdk_image_blur(&img, 2));
    /* the middle column mixes red and blue; the outer columns keep
     * their hue (the zero outside lowers their alpha) */
    unsigned mid_r = fdk_color_r(pixels[2 * W + 3]);
    unsigned mid_b = fdk_color_b(pixels[2 * W + 3]);
    assert(mid_r > 40 && mid_b > 40);
    assert(fdk_color_r(pixels[2 * W + 0]) > 200 && fdk_color_b(pixels[2 * W + 0]) < 80);
    assert(fdk_color_b(pixels[2 * W + 7]) > 200 && fdk_color_r(pixels[2 * W + 7]) < 80);
    assert(fdk_color_a(pixels[0]) < 255); /* the border opens up */
    assert(fdk_color_a(pixels[2 * W + 3]) < 255);

    /* a canvas region blur: the whole canvas behaves like the image,
     * a region keeps its rim */
    fdk_canvas *cv = fdk_canvas_create(W, H);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            fdk_canvas_pixels(cv)[y * W + x] = x < 4 ? RED : BLUE;
    assert(fdk_canvas_blur(cv, 0, 0, 0, 0, 2));
    for (int i = 0; i < W * H; i++)
        assert(fdk_canvas_pixels(cv)[i] == pixels[i]);
    fdk_canvas_destroy(cv);

    cv = fdk_canvas_create(20, 20);
    fdk_canvas_clear(cv, 0xffffffff);
    fdk_canvas_fill_rect(cv, 8, 0, 4, 20, RED);
    fdk_rect taken[4];
    assert(fdk__canvas_take_damage(cv, taken, 4) >= 1);
    assert(fdk_canvas_blur(cv, 6, 6, 8, 8, 1));
    int n = fdk__canvas_take_damage(cv, taken, 4);
    assert(n == 1 && taken[0].x == 6 && taken[0].y == 6 && taken[0].w == 8 &&
           taken[0].h == 8);
    /* the stripe edges inside the region soften (red into white makes
     * pink); the rim stays opaque and the outside is untouched */
    assert(fdk_color_a(px(cv, 6, 6)) == 255);
    assert(fdk_color_r(px(cv, 7, 10)) == 255);
    assert(fdk_color_g(px(cv, 7, 10)) > 0 && fdk_color_g(px(cv, 7, 10)) < 255);
    assert(fdk_color_g(px(cv, 12, 10)) > 0 && fdk_color_g(px(cv, 12, 10)) < 255);
    assert(px(cv, 2, 10) == WHITE && px(cv, 17, 10) == WHITE);
    assert(px(cv, 8, 2) == RED && px(cv, 9, 10) == RED);
    assert(!fdk_canvas_blur(cv, 0, 0, 4, 4, 200));
    assert(!fdk_canvas_blur(NULL, 0, 0, 4, 4, 1));
    assert(fdk_canvas_blur(cv, 100, 100, 5, 5, 1)); /* outside: nothing */
    fdk_canvas_destroy(cv);
}

int main(void)
{
    test_blend_modes();
    test_opacity();
    test_blend_other_primitives();
    test_layers();
    test_masks();
    test_blur();
    printf("composite_regression: all checks passed\n");
    return 0;
}

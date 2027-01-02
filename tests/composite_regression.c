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

/* the picture the blur comparisons draw: an opaque white field, a black
 * pixel at (9, 9) and a grey bar at (14, 4) */
static void paint_field(fdk_canvas *cv)
{
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_fill_rect(cv, 9, 9, 1, 1, BLACK);
    fdk_canvas_fill_rect(cv, 14, 4, 2, 1, GREY);
}

/* every pixel of the square [from, to) must match between the two
 * canvases */
static bool square_matches(const fdk_canvas *a, const fdk_canvas *b, int from,
                           int to)
{
    for (int y = from; y < to; y++)
        for (int x = from; x < to; x++)
            if (px(a, x, y) != px(b, x, y))
                return false;
    return true;
}

/* a rectangle blur inside a layer blurs the layer's pixels at that
 * place (not its origin), keeps the rim from the surrounding pixels,
 * leaves the rest alone and damages the layer when it is composited */
static void test_layer_blur_region(void)
{
    /* the review's picture: a white 16 x 16 layer with a black pixel at
     * (9, 9), blurred at (8, 8, 4, 4) with radius 1 */
    fdk_canvas *cv = fdk_canvas_create(16, 16);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_push_layer(cv, 0, 0, 16, 16));
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_fill_rect(cv, 9, 9, 1, 1, BLACK);
    assert(fdk_canvas_blur(cv, 8, 8, 4, 4, 1));
    assert(fdk_canvas_pop_layer(cv));
    assert(px(cv, 0, 0) == WHITE);          /* the corner is not blurred */
    assert(px(cv, 9, 9) != BLACK);          /* the centre lightens */
    assert(fdk_color_a(px(cv, 9, 9)) == 255 && fdk_color_r(px(cv, 9, 9)) > 0);
    /* outside the rectangle nothing moved */
    assert(px(cv, 7, 9) == WHITE && px(cv, 12, 9) == WHITE);
    assert(px(cv, 9, 7) == WHITE && px(cv, 9, 12) == WHITE);
    assert(px(cv, 8, 0) == WHITE && px(cv, 15, 15) == WHITE);

    /* the same blur on a layer with an offset equals the blur of the
     * same picture drawn directly. The rectangle is in the current
     * buffer's pixels, like the clip rectangle: the layer at (2, 2)
     * holds device (8, 8) at its own (6, 6) */
    fdk_canvas *direct = fdk_canvas_create(20, 20);
    paint_field(direct);
    assert(fdk_canvas_blur(direct, 8, 8, 4, 4, 1));
    fdk_canvas *layered = fdk_canvas_create(20, 20);
    fdk_canvas_clear(layered, BLUE);
    fdk_rect taken[4];
    fdk__canvas_take_damage(layered, taken, 4); /* the clear's damage */
    assert(fdk_canvas_push_layer(layered, 2, 2, 16, 16));
    paint_field(layered);
    assert(fdk_canvas_blur(layered, 6, 6, 4, 4, 1));
    assert(fdk_canvas_pop_layer(layered));
    assert(square_matches(direct, layered, 2, 17));
    assert(px(layered, 0, 0) == BLUE && px(layered, 19, 19) == BLUE);
    int n = fdk__canvas_take_damage(layered, taken, 4);
    assert(n == 1 && taken[0].x == 2 && taken[0].y == 2 && taken[0].w == 16 &&
           taken[0].h == 16);

    /* unshifted, the rectangle names the layer's own pixels: device
     * (10, 10, 4, 4), away from the black pixel */
    fdk_canvas *shifted = fdk_canvas_create(20, 20);
    fdk_canvas_clear(shifted, BLUE);
    assert(fdk_canvas_push_layer(shifted, 2, 2, 16, 16));
    paint_field(shifted);
    assert(fdk_canvas_blur(shifted, 8, 8, 4, 4, 1));
    assert(fdk_canvas_pop_layer(shifted));
    assert(px(shifted, 9, 9) == BLACK && px(shifted, 8, 8) == WHITE);
    assert(px(shifted, 10, 10) != WHITE); /* the blurred field's rim */
    fdk_canvas_destroy(shifted);

    /* nested layers: the blur reaches the innermost buffer, in its
     * pixels (the inner layer at (6, 6) holds device (8, 8) at (2, 2)) */
    fdk_canvas *nested = fdk_canvas_create(20, 20);
    fdk_canvas_clear(nested, BLUE);
    assert(fdk_canvas_push_layer(nested, 2, 2, 16, 16));
    paint_field(nested);
    assert(fdk_canvas_push_layer(nested, 6, 6, 8, 8));
    paint_field(nested);
    assert(fdk_canvas_blur(nested, 2, 2, 4, 4, 1));
    assert(fdk_canvas_pop_layer(nested));
    assert(fdk_canvas_pop_layer(nested));
    assert(square_matches(direct, nested, 2, 17));

    /* a rectangle at the canvas corner, one running past the edge and
     * the whole buffer: the layer and the direct canvas agree there too
     * (the layer sits on nothing, so its opened rim shows as it is) */
    const int rects[][4] = { { 0, 0, 4, 4 }, { 12, 12, 8, 8 }, { 6, 0, 3, 20 },
                             { 0, 0, 0, 0 } };
    for (size_t i = 0; i < sizeof rects / sizeof rects[0]; i++) {
        fdk_canvas *d = fdk_canvas_create(16, 16);
        fdk_canvas *l = fdk_canvas_create(16, 16);
        paint_field(d);
        assert(fdk_canvas_push_layer(l, 0, 0, 16, 16));
        paint_field(l);
        assert(fdk_canvas_blur(d, rects[i][0], rects[i][1], rects[i][2],
                               rects[i][3], (int)i));
        assert(fdk_canvas_blur(l, rects[i][0], rects[i][1], rects[i][2],
                               rects[i][3], (int)i));
        assert(fdk_canvas_pop_layer(l));
        assert(square_matches(d, l, 0, 16));
        fdk_canvas_destroy(d);
        fdk_canvas_destroy(l);
    }
    fdk_canvas_destroy(cv);
    fdk_canvas_destroy(direct);
    fdk_canvas_destroy(layered);
    fdk_canvas_destroy(nested);
}

/* what a mask pixel contributes: its alpha, or its luminosity weighted
 * by the alpha (black and nothing both hide) */
static double mask_value(fdk_color c, fdk_mask_kind kind)
{
    double a = fdk_color_a(c) / 255.;
    if (kind == FDK_MASK_LUMINOSITY)
        return a * (.3 * fdk_color_r(c) + .59 * fdk_color_g(c) +
                    .11 * fdk_color_b(c)) / 255.;
    return a;
}

/* a layer with the given left and right halves composited over a
 * backdrop with `how`: every pixel must be what fdk__composite gives
 * for the layer pixel, transparent ones included */
static void check_layer_formula(fdk_color backdrop, fdk_color left,
                                fdk_color right, const fdk_composite *how,
                                const fdk_image *mask, fdk_blend_mode mode)
{
    fdk_canvas *cv = fdk_canvas_create(8, 8);
    fdk_canvas_clear(cv, backdrop);
    assert(fdk_canvas_push_layer(cv, 0, 0, 8, 8));
    fdk_canvas_fill_rect(cv, 0, 0, 4, 8, left);
    fdk_canvas_fill_rect(cv, 4, 0, 4, 8, right);
    fdk_composite h = *how;
    h.blend = mode;
    h.mask = mask;
    assert(fdk_canvas_pop_layer_ex(cv, &h));
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            fdk_color s = x < 4 ? left : right;
            double op = h.opacity;
            if (mask) {
                int mx = x - (int)lround(h.mask_x), my = y - (int)lround(h.mask_y);
                op *= (mx >= 0 && my >= 0 && mx < mask->w && my < mask->h)
                          ? mask_value(mask->pixels[my * mask->w + mx],
                                       h.mask_kind)
                          : 0;
            }
            fdk_color want = fdk__composite(mode, op, backdrop, s);
            if (px(cv, x, y) != want) {
                printf("mode %d opacity %g at (%d, %d): %08x, formula %08x\n",
                       (int)mode, op, x, y, px(cv, x, y), want);
                assert(false);
            }
        }
    fdk_canvas_destroy(cv);
}

/* Every operator composites a transparent source pixel as the formula
 * says: source-over and its relatives leave the backdrop, but source,
 * clear and the other "in/out" operators have a result of their own.
 * Transparent sources, partially transparent ones, opacity and masks
 * (an alpha mask and a path mask group) all follow the same formula. */
static void test_transparent_source_operators(void)
{
    /* the review's picture: opaque red on the left, nothing on the
     * right, composited with source over blue: the right clears */
    fdk_canvas *cv = fdk_canvas_create(8, 8);
    fdk_canvas_clear(cv, BLUE);
    assert(fdk_canvas_push_layer(cv, 0, 0, 8, 8));
    fdk_canvas_fill_rect(cv, 0, 0, 4, 8, RED);
    fdk_composite how = FDK_COMPOSITE_INIT;
    how.blend = FDK_BLEND_SOURCE;
    assert(fdk_canvas_pop_layer_ex(cv, &how));
    assert(px(cv, 0, 0) == RED);
    assert(px(cv, 7, 0) == 0);
    fdk_canvas_destroy(cv);

    /* an alpha mask keeping the left four columns (opaque black there,
     * nothing elsewhere), and a luminosity mask keeping them (white
     * there, black elsewhere: opaque throughout) */
    uint32_t mask_pixels[8 * 8], lum_pixels[8 * 8];
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            mask_pixels[y * 8 + x] = x < 4 ? 0xff000000u : 0u;
            lum_pixels[y * 8 + x] = x < 4 ? WHITE : BLACK;
        }
    fdk_image mask = { 8, 8, mask_pixels }, lum = { 8, 8, lum_pixels };
    const fdk_color backdrops[] = { BLUE, 0x00000000u, 0x8000ff00u, WHITE };
    const fdk_color halves[][2] = {
        { RED, 0x00000000u },          /* a transparent right half */
        { 0x80ff0000u, 0x0000ff00u }, /* partial, and transparent with colour */
        { 0x00000000u, 0x00000000u }, /* nothing at all */
        { RED, 0x40ffffffu },
    };
    const double opacities[] = { 1, 0.5, 0 };
    for (int m = FDK_BLEND_SOURCE_OVER; m <= FDK_BLEND_LUMINOSITY; m++) {
        for (size_t b = 0; b < sizeof backdrops / sizeof backdrops[0]; b++)
            for (size_t h = 0; h < sizeof halves / sizeof halves[0]; h++)
                for (size_t o = 0; o < sizeof opacities / sizeof opacities[0]; o++) {
                    fdk_composite how = FDK_COMPOSITE_INIT;
                    how.opacity = opacities[o];
                    check_layer_formula(backdrops[b], halves[h][0], halves[h][1],
                                        &how, NULL, (fdk_blend_mode)m);
                    /* the same behind each mask, read both ways */
                    const fdk_image *masks[] = { &mask, &lum };
                    for (size_t k = 0; k < 2; k++)
                        for (int kind = 0; kind < 2; kind++) {
                            how.mask = masks[k];
                            how.mask_kind = kind ? FDK_MASK_LUMINOSITY : FDK_MASK_ALPHA;
                            check_layer_formula(backdrops[b], halves[h][0], halves[h][1],
                                                &how, masks[k], (fdk_blend_mode)m);
                        }
                }
    }

    /* a path mask group: the layer is opaque everywhere, the group
     * keeps a rectangle; with source the rest of the group clears */
    for (int mode = 0; mode < 2; mode++) {
        fdk_canvas *g = fdk_canvas_create(12, 12);
        fdk_canvas_clear(g, BLUE);
        fdk_path *keep = fdk_path_create();
        rect_path(keep, 2, 2, 4, 4);
        assert(fdk_canvas_push_mask(g, keep, FDK_FILL_NONZERO));
        fdk_canvas_fill_rect(g, 0, 0, 12, 12, RED);
        fdk_composite h = FDK_COMPOSITE_INIT;
        h.blend = mode ? FDK_BLEND_SOURCE : FDK_BLEND_SOURCE_OVER;
        assert(fdk_canvas_pop_layer_ex(g, &h));
        assert(px(g, 3, 3) == RED);
        assert(px(g, 0, 0) == (mode ? 0 : BLUE));
        assert(px(g, 11, 11) == (mode ? 0 : BLUE));
        fdk_path_destroy(keep);
        fdk_canvas_destroy(g);
    }
}

/* the drawing primitives write a transparent source through the blend
 * state too: with source the covered pixels clear, with source-over
 * they stay */
static void test_transparent_source_primitives(void)
{
    const fdk_color nothing = 0x00000000u;
    for (int mode = 0; mode < 2; mode++) {
        fdk_blend_mode blend = mode ? FDK_BLEND_SOURCE : FDK_BLEND_SOURCE_OVER;
        fdk_color want = mode ? 0 : GREEN; /* the covered pixel */
        fdk_canvas *cv = fdk_canvas_create(16, 16);
        fdk_canvas_clear(cv, GREEN);
        assert(fdk_canvas_set_blend(cv, blend));
        fdk_canvas_fill_rect(cv, 0, 0, 3, 3, nothing);
        assert(px(cv, 1, 1) == want && px(cv, 4, 1) == GREEN);

        fdk_path *p = fdk_path_create();
        rect_path(p, 4, 4, 4, 4);
        fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, nothing);
        assert(px(cv, 5, 5) == want && px(cv, 3, 5) == GREEN);
        fdk_path_destroy(p);

        /* a 1 px stroke around a 3 x 3 rectangle: the rows along its
         * bottom edge (y = 5) are written, the interior is not */
        p = fdk_path_create();
        rect_path(p, 10, 2, 3, 3);
        fdk_stroke_style style = FDK_STROKE_STYLE_INIT;
        style.width = 1;
        fdk_canvas_stroke_path(cv, p, &style, nothing);
        assert(px(cv, 11, 4) == want && px(cv, 11, 5) == want);
        assert(px(cv, 11, 3) == GREEN);
        fdk_path_destroy(p);

        fdk_round_box box = { 2, 10, 4, 4, { 0, 0, 0, 0 } };
        fdk_canvas_paint_box(cv, box, 0, nothing);
        assert(px(cv, 3, 11) == want && px(cv, 7, 11) == GREEN);

        /* an image whose right half is transparent */
        uint32_t pixels[4 * 4];
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++)
                pixels[y * 4 + x] = x < 2 ? RED : nothing;
        fdk_image img = { 4, 4, pixels };
        fdk_canvas_reset_matrix(cv);
        fdk_canvas_draw_image(cv, &img, 10, 10);
        assert(px(cv, 10, 10) == RED && px(cv, 13, 13) == want);
        /* the same image under a transform */
        fdk_canvas_clear(cv, GREEN);
        assert(fdk_canvas_translate(cv, 0.5, 0.25));
        fdk_canvas_draw_image(cv, &img, 10, 10);
        /* the image now spans 10.5..14.5: (11, 11) lies in its red half,
         * (13, 13) in its transparent one */
        assert(px(cv, 11, 11) == RED && px(cv, 13, 13) == want);
        fdk_canvas_destroy(cv);
    }
    /* opacity scales the source first: nothing left, with source,
     * clears */
    fdk_canvas *cv = fdk_canvas_create(8, 8);
    fdk_canvas_clear(cv, GREEN);
    assert(fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE));
    assert(fdk_canvas_set_opacity(cv, 0));
    fdk_canvas_fill_rect(cv, 2, 2, 4, 4, RED);
    assert(px(cv, 3, 3) == 0 && px(cv, 0, 0) == GREEN);
    fdk_canvas_destroy(cv);
}

/* saves and layers nest: a pop that would close a layer under an open
 * save fails, changes nothing, and balancing the stacks recovers */
/* The buffers of a popped layer are kept for the next one, and a pop
 * under source-over walks the layer's damaged pixels alone: a layer
 * popped empty leaves its backdrop as it was, the layer after it starts
 * from clean samples (a kept buffer is zeroed as a fresh one is), a
 * smaller layer reuses the buffer of a larger one, and what a layer
 * drew outside the damage of the next one does not come back. */
static void test_layer_buffers(void)
{
    fdk_canvas *cv = fdk_canvas_create(40, 30);
    fdk_canvas *reference = fdk_canvas_create(40, 30);
    assert(cv && reference);
    fdk_canvas_clear(cv, 0xff334455);
    fdk_canvas_clear(reference, 0xff334455);
    /* empty layers of several sizes change nothing */
    for (int i = 0; i < 3; i++) {
        int w = i == 0 ? 40 : i == 1 ? 12 : 30, h = i == 0 ? 30 : i == 1 ? 5 : 20;
        assert(fdk_canvas_push_layer(cv, 2, 3, w, h));
        assert(fdk_canvas_pop_layer(cv));
    }
    assert(same_pixels(cv, reference));
    /* a drawn layer, then an empty one of the same size over the same
     * place: the second pop must not repeat the first layer's pixels */
    assert(fdk_canvas_push_layer(cv, 5, 5, 20, 15));
    fdk_canvas_fill_rect(cv, 5, 5, 20, 15, 0xffff0000); /* the parent's coordinates */
    assert(fdk_canvas_pop_layer(cv));
    assert(px(cv, 10, 10) == 0xffff0000 && px(cv, 2, 2) == 0xff334455);
    fdk_canvas_clear(reference, 0xff334455);
    fdk_canvas_fill_rect(reference, 5, 5, 20, 15, 0xffff0000);
    for (int i = 0; i < 2; i++) {
        assert(fdk_canvas_push_layer(cv, 5, 5, 20, 15));
        assert(fdk_canvas_pop_layer(cv));
        assert(same_pixels(cv, reference));
    }
    /* a smaller layer that draws one pixel inside the kept buffer of the
     * larger one: only that pixel changes */
    assert(fdk_canvas_push_layer(cv, 7, 6, 6, 4));
    fdk_canvas_fill_rect(cv, 7, 6, 1, 1, 0xff00ff00);
    assert(fdk_canvas_pop_layer(cv));
    fdk_canvas_fill_rect(reference, 7, 6, 1, 1, 0xff00ff00);
    assert(same_pixels(cv, reference));
    /* a larger layer than any before it */
    assert(fdk_canvas_push_layer(cv, 0, 0, 40, 30));
    fdk_canvas_fill_rect(cv, 39, 29, 1, 1, 0xff0000ff);
    assert(fdk_canvas_pop_layer(cv));
    fdk_canvas_fill_rect(reference, 39, 29, 1, 1, 0xff0000ff);
    assert(same_pixels(cv, reference));
    /* at half opacity too, with the damage far from the drawn pixel */
    fdk_composite how = { FDK_BLEND_SOURCE_OVER, 0.5, NULL, FDK_MASK_ALPHA, 0, 0 };
    assert(fdk_canvas_push_layer(cv, 0, 0, 40, 30));
    fdk_canvas_fill_rect(cv, 30, 3, 4, 4, 0xffffffff);
    assert(fdk_canvas_pop_layer_ex(cv, &how));
    assert(fdk_canvas_push_layer(reference, 0, 0, 40, 30));
    fdk_canvas_fill_rect(reference, 30, 3, 4, 4, 0xffffffff);
    assert(fdk_canvas_pop_layer_ex(reference, &how));
    assert(same_pixels(cv, reference));
    /* an operator that writes everywhere still covers the whole layer */
    fdk_composite clear = { FDK_BLEND_CLEAR, 1, NULL, FDK_MASK_ALPHA, 0, 0 };
    assert(fdk_canvas_push_layer(cv, 0, 0, 40, 30));
    assert(fdk_canvas_pop_layer_ex(cv, &clear));
    for (int y = 0; y < 30; y++)
        for (int x = 0; x < 40; x++)
            assert(px(cv, x, y) == 0);
    /* the 16-bit canvas keeps its samples and view the same way */
    fdk_canvas *deep = fdk_canvas_create16(40, 30);
    fdk_canvas *deep_reference = fdk_canvas_create16(40, 30);
    assert(deep && deep_reference);
    for (int i = 0; i < 2; i++) {
        assert(fdk_canvas_push_layer(deep, 4, 4, 20, 10));
        if (!i)
            fdk_canvas_fill_rect(deep, 4, 4, 20, 10, 0xff00ff00);
        assert(fdk_canvas_pop_layer(deep));
    }
    fdk_canvas_fill_rect(deep_reference, 4, 4, 20, 10, 0xff00ff00);
    assert(memcmp(fdk_canvas_pixels16(deep), fdk_canvas_pixels16(deep_reference),
                  (size_t)40 * 30 * 4 * sizeof(uint16_t)) == 0);
    assert(same_pixels(deep, deep_reference));
    fdk_canvas_destroy(deep);
    fdk_canvas_destroy(deep_reference);
    fdk_canvas_destroy(cv);
    fdk_canvas_destroy(reference);
}

static void test_save_layer_nesting(void)
{
    /* save, layer, save: the pop is refused, the restore closes the
     * inner save, then the pop and the outer restore succeed */
    fdk_canvas *cv = fdk_canvas_create(16, 16);
    fdk_canvas_clear(cv, GREEN);
    assert(fdk_canvas_save(cv));
    assert(fdk_canvas_push_layer(cv, 0, 0, 16, 16));
    assert(fdk_canvas_save(cv));
    fdk_canvas_fill_rect(cv, 4, 4, 4, 4, RED);
    assert(!fdk_canvas_pop_layer(cv));
    assert(fdk_canvas_layer_depth(cv) == 1);
    assert(fdk_canvas_save_depth(cv) == 2);
    assert(px(cv, 5, 5) == RED); /* still drawing inside the layer */
    assert(fdk_canvas_restore(cv));
    assert(fdk_canvas_pop_layer(cv));
    assert(fdk_canvas_restore(cv));
    assert(fdk_canvas_layer_depth(cv) == 0 && fdk_canvas_save_depth(cv) == 0);
    assert(px(cv, 5, 5) == RED && px(cv, 0, 0) == GREEN);
    /* the stacks are usable afterwards */
    assert(fdk_canvas_save(cv));
    assert(fdk_canvas_push_layer(cv, 0, 0, 8, 8));
    fdk_canvas_fill_rect(cv, 1, 1, 2, 2, BLUE);
    assert(fdk_canvas_pop_layer(cv));
    assert(fdk_canvas_restore(cv));
    assert(px(cv, 1, 1) == BLUE && px(cv, 5, 5) == RED);
    fdk_canvas_destroy(cv);

    /* layer, save: the same, and the reverse order (a restore under an
     * open layer) is refused as before */
    cv = fdk_canvas_create(8, 8);
    assert(fdk_canvas_push_layer(cv, 0, 0, 8, 8));
    assert(fdk_canvas_save(cv));
    assert(!fdk_canvas_pop_layer(cv));
    assert(fdk_canvas_restore(cv));
    assert(fdk_canvas_pop_layer(cv));
    assert(!fdk_canvas_restore(cv));
    /* a save from before the layer is not restored inside it (as
     * before), and the inner save is; then the stacks close in order */
    assert(fdk_canvas_save(cv));
    assert(fdk_canvas_push_layer(cv, 0, 0, 4, 4));
    assert(!fdk_canvas_restore(cv));
    assert(fdk_canvas_save(cv));
    assert(!fdk_canvas_pop_layer(cv));
    assert(fdk_canvas_save_depth(cv) == 2 && fdk_canvas_layer_depth(cv) == 1);
    assert(fdk_canvas_restore(cv));
    assert(fdk_canvas_pop_layer(cv));
    assert(fdk_canvas_restore(cv));
    assert(fdk_canvas_save_depth(cv) == 0 && fdk_canvas_layer_depth(cv) == 0);
    fdk_canvas_destroy(cv);
}

/* A gallery of gradients — linear and radial, both directions, origins
 * on and off the canvas, boxes with and without rounded corners, widths
 * that leave a tail of one to three pixels, translucent stops, a layer
 * and a 16-bit canvas — drawn with the scalar gradient span and with the
 * vector one (the SIMD dispatch selected again through FDK_SIMD): the
 * pixels must be identical, as the kernel runs the scalar operations
 * four lanes at a time. */
static void gradient_gallery(fdk_canvas *cv)
{
    fdk_canvas_clear(cv, 0xFFFFFFFFu);
    static const fdk_gradient gradients[] = {
        { 0, 0, 120, 90, 0xFFFF0000u, 0xFF0000FFu, false },
        { -20, 0, 140, 0, 0xFF00C000u, 0xFFFFE000u, false },
        { 100, 50, 10, 50, 0xFF102030u, 0xFFF0E0D0u, false },
        { 60, 45, 60, 85, 0xFFFFFFFFu, 0xFF000000u, true },
        { -15, 95, 20, 95, 0xFF3366FFu, 0xFF66FF33u, true },
        { 0, 0, 7, 3, 0xFF8040C0u, 0xFFC04080u, false },
        { 30, 10, 30, 80, 0x80FF0000u, 0x400000FFu, false },
    };
    static const fdk_round_box boxes[] = {
        { 5.5, 7.25, 100, 70, { 12, 12, 12, 12 } },
        { 0, 0, 120, 90, { 0, 0, 0, 0 } },
        { 10.5, 20.5, 37, 41, { 8, 0, 6, 20 } },
        { -10, -10, 140, 110, { 30, 30, 30, 30 } },
        { 100.25, 60.75, 40, 40, { 4, 4, 4, 4 } },
    };
    for (size_t g = 0; g < sizeof gradients / sizeof gradients[0]; g++)
        for (size_t b = 0; b < sizeof boxes / sizeof boxes[0]; b++)
            fdk_canvas_gradient(cv, boxes[b], gradients[g]);
    assert(fdk_canvas_push_layer(cv, 20, 15, 80, 60));
    fdk_canvas_gradient(cv, boxes[0], gradients[0]);
    fdk_canvas_gradient(cv, boxes[2], gradients[3]);
    assert(fdk_canvas_pop_layer(cv));
}

static void test_gradient_kernels(void)
{
    const char *pin = getenv("FDK_SIMD");
    char *saved = pin ? strdup(pin) : NULL;
    fdk_canvas *canvases[2];
    fdk_canvas *deep[2];
    for (int form = 0; form < 2; form++) {
        setenv("FDK_SIMD", form ? "avx2" : "scalar", 1);
        fdk__simd_init();
        canvases[form] = fdk_canvas_create(120, 90);
        deep[form] = fdk_canvas_create16(120, 90);
        assert(canvases[form] && deep[form]);
        gradient_gallery(canvases[form]);
        gradient_gallery(deep[form]);
    }
    if (saved)
        setenv("FDK_SIMD", saved, 1);
    else
        unsetenv("FDK_SIMD");
    free(saved);
    fdk__simd_init();
    /* the gallery is a gradient: many colours, not one flat fill */
    unsigned long colours = 0;
    for (int y = 0; y < 90; y++)
        for (int x = 0; x < 120; x++)
            colours += px(canvases[0], x, y) != px(canvases[0], x == 0 ? 1 : x - 1, y);
    assert(colours > 300);
    assert(same_pixels(canvases[0], canvases[1]));
    assert(fdk_canvas_width(deep[0]) == 120 && fdk_canvas_height(deep[0]) == 90);
    assert(memcmp(fdk_canvas_pixels16(deep[0]), fdk_canvas_pixels16(deep[1]),
                  (size_t)120 * 90 * 4 * sizeof(uint16_t)) == 0);
    for (int form = 0; form < 2; form++) {
        fdk_canvas_destroy(canvases[form]);
        fdk_canvas_destroy(deep[form]);
    }
}

int main(void)
{
    test_gradient_kernels();
    test_blend_modes();
    test_opacity();
    test_blend_other_primitives();
    test_layers();
    test_masks();
    test_blur();
    test_layer_blur_region();
    test_transparent_source_operators();
    test_transparent_source_primitives();
    test_save_layer_nesting();
    test_layer_buffers();
    printf("composite_regression: all checks passed\n");
    return 0;
}

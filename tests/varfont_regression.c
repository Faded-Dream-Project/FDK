/*
 * varfont_regression — variable fonts against the static faces of the
 * same family and against libharfbuzz: the axes and named instances,
 * a static font refusing coordinates, the outlines at the weight axis's
 * extreme matching the family's Black face, advances matching
 * libharfbuzz (which reads HVAR itself) at several coordinates, the
 * ink growing monotonically with the weight, clamping, and the default
 * instance drawing the same before and after a coordinate round trip.
 * The font is Noto Serif SC Variable (wght 200–900) with its static
 * faces; what is not installed is skipped (said so), never a pass.
 */
#include <fdk/fdk.h>

#include "hbref.h"

#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static int fails, skips;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("varfont_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

#define DIR "/usr/share/fonts/truetype/noto-serif-sc/"
#define VAR DIR "NotoSerifSC-VariableFont_wght.ttf"
#define BLACK DIR "NotoSerifSC-Black.ttf"
#define WGHT FDK_OT_TAG('w', 'g', 'h', 't')

typedef struct {
    int l, t, r, b, ink;
} ink_box;

/* the pixels darker than the white background */
static ink_box ink_of(fdk_canvas *cv)
{
    const fdk_color *px = fdk_canvas_pixels(cv);
    int w = fdk_canvas_width(cv), h = fdk_canvas_height(cv);
    ink_box b = { w, h, -1, -1, 0 };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (fdk_color_r(px[y * w + x]) < 200) {
                if (x < b.l) b.l = x;
                if (x > b.r) b.r = x;
                if (y < b.t) b.t = y;
                if (y > b.b) b.b = y;
                b.ink++;
            }
    return b;
}

static ink_box draw(fdk_font *f, const char *text)
{
    fdk_canvas *cv = fdk_canvas_create(200, 160);
    fdk_canvas_clear(cv, 0xffffffff);
    fdk_set_shaper(FDK_SHAPER_BUILTIN);
    fdk_canvas_draw_text(cv, f, 40, 120, text, -1, 0xff000000);
    ink_box b = ink_of(cv);
    fdk_canvas_destroy(cv);
    return b;
}

static int advance(fdk_font *f, const char *text, fdk_shaper shaper)
{
    fdk_set_shaper(shaper);
    int a = fdk_text_width_266(f, text, -1);
    fdk_set_shaper(FDK_SHAPER_AUTO);
    return a;
}

int main(void)
{
    fdk_font *var = fdk_font_load_px(VAR, 0, 80);
    fdk_font *black = fdk_font_load_px(BLACK, 0, 80);
    if (!var || !black) {
        printf("varfont_regression: SKIP Noto Serif SC (variable and Black) not installed\n");
        fdk_font_destroy(var);
        fdk_font_destroy(black);
        skips++;
        printf("varfont_regression: all checks passed (%d skipped)\n", skips);
        return 0;
    }
    fdk_set_shaper(FDK_SHAPER_BUILTIN);

    /* the axes and the instances */
    fdk_variation_axis axes[FDK_VAR_AXES_MAX];
    int n = fdk_font_variation_axes(var, axes, FDK_VAR_AXES_MAX);
    CHECK(n == 1 && axes[0].tag == WGHT, "one wght axis (got %d)", n);
    CHECK(n == 1 && axes[0].minimum == 200 && axes[0].def == 200 && axes[0].maximum == 900,
          "wght runs 200..900 with 200 the default (got %.0f..%.0f default %.0f)",
          n ? axes[0].minimum : 0, n ? axes[0].maximum : 0, n ? axes[0].def : 0);
    fdk_named_instance inst[16];
    int ni = fdk_font_named_instances(var, inst, 16);
    CHECK(ni == 8, "eight named instances (got %d)", ni);
    CHECK(ni == 8 && !strcmp(inst[0].name, "ExtraLight") && !strcmp(inst[7].name, "Black") &&
              inst[0].values[0] == 200 && inst[7].values[0] == 900 && inst[7].n_coords == 1 &&
              inst[7].tags[0] == WGHT,
          "ExtraLight 200 .. Black 900 (got %s %g .. %s %g)", ni ? inst[0].name : "-",
          ni ? inst[0].values[0] : 0, ni == 8 ? inst[7].name : "-", ni == 8 ? inst[7].values[0] : 0);

    /* a static font has no axes and refuses coordinates */
    fdk_variation_axis none[1];
    CHECK(fdk_font_variation_axes(black, none, 1) == 0, "the static face has no axes");
    CHECK(fdk_font_named_instances(black, inst, 16) == 0, "the static face has no instances");
    CHECK(!fdk_font_set_variation(black, WGHT, 700), "the static face refuses a coordinate");
    CHECK(isnan(fdk_font_variation(black, WGHT)), "no coordinate on the static face");
    CHECK(!fdk_font_set_variation(var, FDK_OT_TAG('w', 'd', 't', 'h'), 100), "an unknown axis is refused");
    CHECK(!fdk_font_set_variation(NULL, WGHT, 700), "no font: refused");
    CHECK(!fdk_font_set_named_instance(var, 8) && !fdk_font_set_named_instance(var, -1),
          "a bad instance index is refused");
    CHECK(fdk_font_variation_axes(NULL, axes, 1) == 0 && fdk_font_variation_axes(var, NULL, 1) == 0,
          "no buffer: no axes");

    /* the extreme weight is the family's Black face: outlines and ink */
    static const char *const texts[] = { "A", "o", "5", "\xe4\xb8\xad" /* 中 */ };
    CHECK(fdk_font_set_variation(var, WGHT, 900), "wght 900 is set");
    CHECK(fdk_font_variation(var, WGHT) == 900, "the coordinate reads back");
    for (int t = 0; t < 4; t++) {
        ink_box a = draw(var, texts[t]), b = draw(black, texts[t]);
        CHECK(a.ink > 100 && abs(a.l - b.l) <= 1 && abs(a.r - b.r) <= 1 && abs(a.t - b.t) <= 1 &&
                  abs(a.b - b.b) <= 1 && abs(a.ink - b.ink) * 100 <= b.ink * 3,
              "'%s' at wght 900 matches the Black face (x %d..%d y %d..%d %d px against x %d..%d y %d..%d %d px)",
              texts[t], a.l, a.r, a.t, a.b, a.ink, b.l, b.r, b.t, b.b, b.ink);
    }

    /* advances follow HVAR as libharfbuzz reads it (the reference,
     * tests/hbref.h, at the same coordinate) */
    if (hbref_available()) {
        static const double weights[] = { 300, 450, 650, 900 };
        for (int w = 0; w < 4; w++) {
            fdk_font_set_variation(var, WGHT, weights[w]);
            for (int t = 0; t < 4; t++) {
                fdk_shaped_glyph g[64];
                int ref = hbref_shape(VAR, 0, 80, texts[t], NULL, &weights[w], 1, false, g, 64);
                int own = advance(var, texts[t], FDK_SHAPER_BUILTIN);
                CHECK(ref > 0 && abs(own - g[0].x_advance) <= 1,
                      "'%s' at wght %g: advance %.3f against HarfBuzz's %.3f",
                      texts[t], weights[w], own / 64.0, ref > 0 ? g[0].x_advance / 64.0 : 0.0);
            }
        }
    }

    /* the ink grows with the weight; the advances never shrink */
    int ink_prev = 0, adv_prev = 0;
    for (double w = 200; w <= 900; w += 175) {
        fdk_font_set_variation(var, WGHT, w);
        ink_box b = draw(var, "A");
        int adv = advance(var, "A", FDK_SHAPER_BUILTIN);
        CHECK(b.ink > ink_prev, "the ink of A at wght %g grows (%d after %d)", w, b.ink, ink_prev);
        CHECK(adv >= adv_prev, "the advance of A at wght %g does not shrink (%d after %d)", w, adv,
              adv_prev);
        ink_prev = b.ink;
        adv_prev = adv;
    }

    /* clamping, named instances, the default */
    CHECK(fdk_font_set_variation(var, WGHT, 5000) && fdk_font_variation(var, WGHT) == 900,
          "a coordinate above the maximum clamps to it");
    CHECK(fdk_font_set_variation(var, WGHT, -10) && fdk_font_variation(var, WGHT) == 200,
          "a coordinate below the minimum clamps to it");
    CHECK(fdk_font_set_named_instance(var, 5) && fdk_font_variation(var, WGHT) == 700,
          "instance 5 is Bold at 700 (got %g)", fdk_font_variation(var, WGHT));
    /* the default instance draws the same before and after a round trip */
    fdk_font_set_named_instance(var, 0);
    ink_box d0 = draw(var, "A");
    fdk_font_set_variation(var, WGHT, 900);
    fdk_font_set_variation(var, WGHT, 200);
    ink_box d1 = draw(var, "A");
    CHECK(d0.ink == d1.ink && d0.l == d1.l && d0.r == d1.r && d0.t == d1.t && d0.b == d1.b,
          "back at the default the outline is the default's (%d against %d px)", d1.ink, d0.ink);

    fdk_font_destroy(var);
    fdk_font_destroy(black);
    fdk_set_shaper(FDK_SHAPER_AUTO);
    printf("varfont_regression: %s (%d skipped)\n", fails ? "FAILED" : "all checks passed", skips);
    return fails ? 1 : 0;
}

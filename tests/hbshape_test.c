/* Shaping test: the built-in engine's structure (glyphs, clusters,
 * advances, empty input, drawing) and the Arabic text pipeline —
 * fdk_shape_arabic and fdk_bidi_reorder produce the visual string
 * draw_text receives — cross-validated against libharfbuzz (the
 * reference, tests/hbref.h, when the library and DejaVu Sans are
 * installed). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "fdk/fdk.h"
#include "fdk/fdk_unicode.h"
#include "hbref.h"

static int fails;

static void check(const char *name, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok)
        fails++;
}

/* the built-in Arabic pipeline: contextual forms, then the RTL
 * reorder — the visual string draw_text receives */
static bool arabic_visual(const char *logical, char *out, size_t cap)
{
    char shaped[128];
    size_t n = fdk_shape_arabic(logical, shaped, sizeof shaped);
    if (!n)
        return false;
    return fdk_bidi_reorder(shaped, out, cap) != 0;
}

static void test_common(fdk_font *f, const char *path)
{
    fdk_shaped_glyph gs[64];

    /* structure: gids, advances, clusters */
    size_t n = fdk_font_shape(f, "AVi", -1, gs, 64, FDK_SHAPE_VISUAL);
    check("shape: one glyph per ASCII letter with clusters",
          n == 3 && gs[0].gid && gs[1].gid && gs[2].gid
          && gs[0].cluster == 0 && gs[1].cluster == 1
          && gs[2].cluster == 2 && gs[0].x_advance > 0);
    n = fdk_font_shape(f, "", 0, gs, 64, 0);
    check("shape: empty input", n == 0);
    check("shape: every shaper is the built-in engine",
          fdk_shaper_last() == FDK_SHAPER_BUILTIN && !fdk_harfbuzz_available() &&
          fdk_set_shaper(FDK_SHAPER_HARFBUZZ) == 0 &&
          fdk_font_shape(f, "AVi", -1, gs, 64, 0) == 3 &&
          fdk_shaper_last() == FDK_SHAPER_BUILTIN);

    /* the Arabic pipeline: the presentation forms the shaper picks, in
     * the order the reorder produces, draw as many glyphs as the
     * logical string has letters */
    const char *word = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7"; /* مرحبا */
    char visual[128];
    check("shape: arabic pipeline visualizes", arabic_visual(word, visual, sizeof visual));
    fdk_shaped_glyph b[64];
    size_t nb = fdk_font_shape(f, visual, -1, b, 64, FDK_SHAPE_VISUAL);
    check("shape: the visual presentation forms shape to five glyphs", nb == 5);

    /* the reference: libharfbuzz on the logical string (in its visual
     * order) agrees with libharfbuzz on the pipeline's visual output
     * and with the built-in engine on the logical string */
    if (path && hbref_available()) {
        fdk_shaped_glyph a[64], r[64], v[64];
        size_t na = fdk_font_shape(f, word, -1, a, 64, 0);
        int nr = hbref_shape(path, 0, 24, word, NULL, NULL, 0, false, r, 64);
        int nv = hbref_shape(path, 0, 24, visual, NULL, NULL, 0, true, v, 64);
        bool same = na == 5 && nr == 5 && nv == 5;
        for (int i = 0; same && i < 5; i++)
            /* the built-in engine keeps the logical order, HarfBuzz
             * reverses right-to-left text */
            same = a[i].gid == r[4 - i].gid && a[i].x_advance == r[4 - i].x_advance &&
                   r[i].gid == v[i].gid && r[i].x_advance == v[i].x_advance;
        check("shape: libharfbuzz agrees with the built-in engine and the arabic pipeline", same);
    } else {
        printf("hbshape_test: reference skipped (%s)\n",
               path ? "libharfbuzz not installed" : "DejaVu Sans not installed");
    }

    /* drawing: the shaped run draws ink and advances the pen */
    fdk_canvas *cv = fdk_canvas_create(200, 60);
    if (cv) {
        fdk_canvas_fill_rect(cv, 0, 0, 200, 60, FDK_RGBA(0, 0, 0, 255));
        int pen = fdk_canvas_draw_text(cv, f, 8, 40, "AV", -1, FDK_RGBA(255, 255, 255, 255));
        int ink = 0;
        const fdk_color *px = fdk_canvas_pixels(cv);
        for (size_t i = 0; i < 200 * 60; i++)
            if (fdk_color_r(px[i]) > 40)
                ink++;
        check("draw_text renders and advances", pen > 8 && ink > 50);
        fdk_canvas_destroy(cv);
    }
}

int main(void)
{
    /* DejaVu Sans has the Arabic letters the reference comparison needs;
     * without it the default font runs the other checks */
    static const char *const dejavu = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    const char *path = access(dejavu, R_OK) == 0 ? dejavu : NULL;
    fdk_font *f = path ? fdk_font_load(path, 0, 24) : NULL;
    if (!f)
        f = fdk_font_load_default(24);
    if (!f) {
        printf("hbshape_test: no font\n");
        return 1;
    }
    test_common(f, path);
    fdk_font_destroy(f);
    printf(fails ? "hbshape_test: %d FAILURES\n" : "hbshape_test: all shaping checks passed\n",
           fails);
    return fails ? 1 : 0;
}

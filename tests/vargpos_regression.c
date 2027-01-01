/*
 * vargpos_regression — GPOS device tables on a variable font: the
 * VariationIndex tables (the deltas of GDEF's variation store at the
 * font's coordinates) and the hinting tables (deltas keyed by the pixel
 * size) in a pair adjustment, single adjustments and mark attachments
 * (anchors of formats 2 and 3), on a generated fixture
 * (tests/gen_vargpos_font.py). Every glyph's placement and advance is
 * compared with libharfbuzz's for six strings, three pixel sizes and six
 * coordinates (tests/hbref.h, when the library is installed), and the
 * hand-computed values of the fixture's design are checked. HarfBuzz's own
 * font functions give no contour points, so for the anchors of format 2 it
 * places the mark by the anchors' coordinates; FDK uses the points, as
 * FreeType-based engines do, and both results are checked.
 */
#include "fdk_font.h"
#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_VARGPOS_FIXTURE
#define FDK_VARGPOS_FIXTURE "build/vargpos.ttf"
#endif

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("vargpos_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

static const double coords[][2] = {
    { 400, 100 }, { 700, 100 }, { 900, 100 }, { 400, 75 }, { 900, 75 }, { 650, 82.5 },
};
static const double sizes[] = { 20, 12, 16 };
static const char *const texts[] = { "AV", "Aa", "V", "a", "a\xCC\x81", "A\xCC\x81" };

static fdk_font *load(const uint8_t *data, size_t size, double px, const double *c)
{
    fdk_font *f = fdk_font_load_mem(data, size, 0, px);
    if (!f)
        return NULL;
    fdk_font_set_variation(f, FDK_OT_TAG('w', 'g', 'h', 't'), c[0]);
    fdk_font_set_variation(f, FDK_OT_TAG('w', 'd', 't', 'h'), c[1]);
    return f;
}

/* FDK's and HarfBuzz's positions of a string */
static void compare(const uint8_t *data, size_t size, const char *text, double px,
                    const double *c, int reference)
{
    int contour_anchors = !strcmp(text, "A\xCC\x81");
    fdk_font *f = load(data, size, px, c);
    if (!f) {
        CHECK(f != NULL, "the font loads");
        return;
    }
    fdk_shaped_glyph g[8], h[8];
    size_t n = fdk_font_shape(f, text, -1, g, 8, 0);
    CHECK(n >= 1 && n <= 8, "\"%s\" at %g px: %zu glyphs", text, px, n);
    if (!reference) {
        fdk_font_destroy(f);
        return;
    }
    int m = hbref_shape_data(data, size, 0, px, text, NULL, c, 2, false, h, 8);
    CHECK(m == (int)n, "\"%s\" at %g px, (%g, %g): %d glyphs, HarfBuzz %d", text, px, c[0],
          c[1], (int)n, m);
    for (int k = 0; k < m && k < (int)n; k++) {
        if (contour_anchors && k == 1) {
            /* HarfBuzz has no contour points for its own font functions: it
             * takes the anchors' coordinates (0, 0), which puts the mark at
             * the base's origin once the base's advance is taken off. FDK's
             * point-based place is the hand-computed check above. */
            CHECK(h[k].x_offset == -h[0].x_advance && h[k].y_offset == 0,
                  "\"%s\" at %g px, (%g, %g): HarfBuzz places the mark at (%d, %d) by the "
                  "coordinates, expected (%d, 0)", text, px, c[0], c[1], h[k].x_offset,
                  h[k].y_offset, -h[0].x_advance);
            continue;
        }
        CHECK(g[k].gid == h[k].gid && g[k].x_advance == h[k].x_advance &&
                  g[k].x_offset == h[k].x_offset && g[k].y_offset == h[k].y_offset,
              "\"%s\" glyph %d at %g px, (%g, %g): gid %u advance %d place (%d, %d), "
              "HarfBuzz gid %u advance %d place (%d, %d)",
              text, k, px, c[0], c[1], g[k].gid, g[k].x_advance, g[k].x_offset, g[k].y_offset,
              h[k].gid, h[k].x_advance, h[k].x_offset, h[k].y_offset);
    }
    fdk_font_destroy(f);
}

/* one glyph's position of `text` at a size and coordinates */
static void position(const uint8_t *data, size_t size, const char *text, double px,
                     const double *c, int at, int *adv, int *x, int *y)
{
    fdk_font *f = load(data, size, px, c);
    fdk_shaped_glyph g[8];
    size_t n = f ? fdk_font_shape(f, text, -1, g, 8, 0) : 0;
    if (at < (int)n) {
        *adv = g[at].x_advance;
        *x = g[at].x_offset;
        *y = g[at].y_offset;
    } else {
        *adv = *x = *y = -99999;
    }
    fdk_font_destroy(f);
}

#define EXPECT(text, px, wght, wdth, at, adv, x, y)                                   \
    do {                                                                              \
        double c_[2] = { (wght), (wdth) };                                            \
        int a_ = -1, x_ = -1, y_ = -1;                                                \
        position(data, size, (text), (px), c_, (at), &a_, &x_, &y_);                   \
        CHECK(a_ == (adv) && x_ == (x) && y_ == (y),                                  \
              "\"%s\" glyph %d at %g px, (%g, %g): advance %d place (%d, %d), "        \
              "expected %d (%d, %d)", (text), (at), (double)(px), (double)(wght),      \
              (double)(wdth), a_, x_, y_, (adv), (x), (y));                            \
    } while (0)

int main(void)
{
    size_t size = 0;
    uint8_t *data = hbref_read(FDK_VARGPOS_FIXTURE, &size);
    if (!data) {
        printf("vargpos_regression: cannot read " FDK_VARGPOS_FIXTURE "\n");
        return 1;
    }
    /* The hand-computed values (20 px: 1.28 units to a pixel). A mark's
     * offset is measured from where its own advance would put it, after
     * the base's, so the anchor difference less the base's advance (600
     * units: 768 at 20 px) is the place. */
    /* the pair adjustment: -100 units, then the VariationIndex deltas
     * (150 on the weight's region, 40 on the width's, 190 on the shared
     * one: all three at (900, 75)) */
    EXPECT("AV", 20, 400, 100, 0, 768 - 128, 0, 0);
    EXPECT("AV", 20, 900, 100, 0, 768 - 128 + 192, 0, 0);
    EXPECT("AV", 20, 400, 75, 0, 768 - 128 + 51, 0, 0);
    EXPECT("AV", 20, 900, 75, 0, 768 - 128 + 192 + 51 + 243, 0, 0);
    /* the placements: a VariationIndex on x (-30 on the weight's region),
     * a hinting table on y (a pixel down from 8 to 15 px, nothing at 20) */
    EXPECT("Aa", 20, 400, 100, 0, 768, 0, 64);
    EXPECT("Aa", 20, 900, 100, 0, 768, -38, 64);
    EXPECT("Aa", 12, 400, 100, 0, 461, 0, 38 - 64);
    EXPECT("Aa", 12, 900, 100, 0, 461, -23, 38 - 64);
    /* the single adjustment through a VariationIndex (-45 on the weight's
     * region and -45 on the shared one) */
    EXPECT("V", 20, 400, 100, 0, 768, 0, 0);
    EXPECT("V", 20, 900, 100, 0, 768, -58, 0);
    EXPECT("V", 20, 650, 100, 0, 768, -29, 0);
    /* the hinting table: two pixels to the right at 16 px only */
    EXPECT("a", 16, 400, 100, 0, 614, 128, 0);
    EXPECT("a", 20, 400, 100, 0, 768, 0, 0);
    EXPECT("a", 12, 400, 100, 0, 461, 0, 0);
    /* the mark on 'a': anchors of format 3 with VariationIndex tables on
     * both (base x +20 at wght; mark y +25 at wdth, x -10 on both axes):
     * the deltas round one at a time */
    EXPECT("a\xCC\x81", 20, 400, 100, 1, 0, 128 - 768, -128);
    EXPECT("a\xCC\x81", 20, 900, 100, 1, 0, 128 + 26 - 768, -128);
    EXPECT("a\xCC\x81", 20, 400, 75, 1, 0, 128 - 768, -160);
    EXPECT("a\xCC\x81", 20, 900, 75, 1, 0, 128 + 51 + 13 - 768, -192);
    /* the mark on 'A': anchors of format 2 (contour points 2 of 'A' and 1
     * of the mark: (500, 700) and (100, 600) once the glyphs sit at their
     * left side bearings) */
    EXPECT("A\xCC\x81", 20, 400, 100, 1, 0, 512 - 768, 128);
    EXPECT("A\xCC\x81", 20, 900, 75, 1, 0, 512 - 768, 128);

    /* libharfbuzz, when installed */
    int reference = hbref_available();
    if (reference) {
        for (size_t t = 0; t < sizeof texts / sizeof texts[0]; t++)
            for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; s++)
                for (size_t c = 0; c < sizeof coords / sizeof coords[0]; c++)
                    compare(data, size, texts[t], sizes[s], coords[c], 1);
    }
    free(data);
    printf("vargpos_regression: %s%s\n", fails ? "FAILED" : "all checks passed",
           reference ? " (and HarfBuzz agrees on every glyph)"
                     : " (libharfbuzz not installed: the reference skipped)");
    return fails ? 1 : 0;
}

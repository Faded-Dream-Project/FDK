/*
 * cff2_regression — variable OpenType fonts whose outlines are Type 2
 * charstrings with blends (the CFF2 table): the generated fixture
 * (tests/gen_cff2_fixture.py) has three glyphs whose blends read two
 * regions of one axis, the third through the data subtable its
 * charstring's vsindex names (the others through the one the font
 * DICT's private DICT names). The ink is checked pixel by pixel at the
 * default, half way, at four fifths and at the peak (fontTools' instancer
 * gives the same outlines), every outline against libharfbuzz's glyph
 * extents at the same coordinates, the named instance, a static CFF2 font (the
 * fvar table removed: the blends collapse to their operands) and a blend
 * whose count does not match its operands (the glyph is not drawn, the
 * font stays usable).
 */
#include <fdk/fdk.h>

#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_CFF2_FIXTURE
#define FDK_CFF2_FIXTURE "build/cff2_fixture.otf"
#endif

static int fails, skipped;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fails++;                                                       \
            printf("cff2_regression: FAIL %s:%d: ", __FILE__, __LINE__);   \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

/* any ink darker than the background: a sliver of a pixel counts too
 * (the tip of the triangle's top row covers less than half a pixel) */
#define INK_R 250

/* the ink of a drawn glyph: its extents, the centre column of the ink
 * in its top row and the rightmost ink of the row through y = 90 */
typedef struct {
    int l, r, t, b, any, top_centre, row_right;
} ink;

static ink ink_of(fdk_canvas *cv, int w, int h)
{
    ink k = { 9999, -1, 9999, -1, 0, -1, -1 };
    int top_sum = 0, top_n = 0;
    const fdk_color *px = fdk_canvas_pixels(cv);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (fdk_color_r(px[y * w + x]) < INK_R) {
                if (x < k.l)
                    k.l = x;
                if (x > k.r)
                    k.r = x;
                if (y < k.t) {
                    k.t = y;
                    top_sum = top_n = 0;
                }
                if (y > k.b)
                    k.b = y;
                k.any = 1;
                if (y == 90 && x > k.row_right)
                    k.row_right = x;
                if (y == k.t) {
                    top_sum += x;
                    top_n++;
                }
            }
    k.top_centre = top_n ? top_sum / top_n : -1;
    return k;
}

static ink draw(fdk_font *f, const char *text)
{
    fdk_canvas *cv = fdk_canvas_create(64, 128);
    ink k = { 0, 0, 0, 0, 0, -1, -1 };
    if (!cv)
        return k;
    fdk_canvas_clear(cv, 0xFFFFFFFF);
    fdk_canvas_draw_text(cv, f, 0, 100, text, -1, 0xFF000000);
    k = ink_of(cv, 64, 128);
    fdk_canvas_destroy(cv);
    return k;
}

/* the ink of both glyphs against the design's values (units at 200 px
 * per em and 1000 units: 0.2 px a unit) and libharfbuzz's extents */
static void check_weight(fdk_font *font, double wght, int right, int apex, int apex_top)
{
    CHECK(fdk_font_set_variation(font, FDK_OT_TAG('w', 'g', 'h', 't'), wght), "wght %g is set",
          wght);
    ink e = draw(font, "\xEE\x84\x80"); /* U+E100: the edge */
    ink p = draw(font, "\xEE\x84\x81"); /* U+E101: the peak */
    ink q = draw(font, "\xEE\x84\x82"); /* U+E102: the peak on region 1 */
    CHECK(e.any && abs(e.l - 2) <= 1 && abs(e.r - right) <= 1,
          "wght %g: the rectangle spans %d..%d px (2..%d expected)", wght, e.l, e.r, right);
    CHECK(e.row_right >= right - 1, "wght %g: the right edge is straight to its end (row 90 "
                                    "reaches %d)", wght, e.row_right);
    CHECK(p.any && abs(p.top_centre - apex) <= 1 && abs(p.t - apex_top) <= 1,
          "wght %g: the apex is at column %d in row %d (%d and %d expected)", wght, p.top_centre,
          p.t, apex, apex_top);
    /* region 1 alone: the apex moves sideways only */
    CHECK(q.any && abs(q.top_centre - apex) <= 1 && abs(q.t - 76) <= 1,
          "wght %g: on region 1 the apex is at column %d in row %d (%d and 76 expected)", wght,
          q.top_centre, q.t, apex);
    /* libharfbuzz's extents of the same glyphs, 26.6 px (y up; its height
     * is negative, so y_bearing alone is the top of the ink) */
    int32_t ext[4];
    if (!hbref_glyph_extents(FDK_CFF2_FIXTURE, 0, 200, &wght, 1, 1, ext)) {
        skipped++;
        return;
    }
    /* x_bearing + width is the right edge */
    CHECK(abs(FDK_26_6_ROUND(ext[0] + ext[2]) - right) <= 1,
          "wght %g: the rectangle's right edge is %d px, libharfbuzz %d", wght, right,
          FDK_26_6_ROUND(ext[0] + ext[2]));
    if (hbref_glyph_extents(FDK_CFF2_FIXTURE, 0, 200, &wght, 1, 2, ext))
        CHECK(abs((100 - FDK_26_6_ROUND(ext[1])) - apex_top) <= 1,
              "wght %g: the apex's top row is %d, libharfbuzz %d", wght, apex_top,
              100 - FDK_26_6_ROUND(ext[1]));
    else
        skipped++;
    if (hbref_glyph_extents(FDK_CFF2_FIXTURE, 0, 200, &wght, 1, 3, ext))
        CHECK(abs((100 - FDK_26_6_ROUND(ext[1])) - 76) <= 1,
              "wght %g: on region 1 the apex's top row is %d, libharfbuzz %d", wght, q.t,
              100 - FDK_26_6_ROUND(ext[1]));
    else
        skipped++;
}

/* the fixture changed in one byte sequence (every place it occurs) */
static uint8_t *patched(const uint8_t *data, size_t size, const uint8_t *from, const uint8_t *to,
                        size_t n, int *hits)
{
    uint8_t *copy = malloc(size);
    if (!copy)
        return NULL;
    memcpy(copy, data, size);
    *hits = 0;
    for (size_t i = 0; i + n <= size; i++)
        if (!memcmp(copy + i, from, n)) {
            memcpy(copy + i, to, n);
            (*hits)++;
        }
    return copy;
}

int main(void)
{
    size_t size = 0;
    uint8_t *data = hbref_read(FDK_CFF2_FIXTURE, &size);
    CHECK(data != NULL, "the fixture reads");
    fdk_font *font = fdk_font_load_px(FDK_CFF2_FIXTURE, 0, 200);
    CHECK(font, "the fixture loads: %s", fdk_last_error());
    if (!font) {
        free(data);
        return 1;
    }
    /* the right edge in units: 110, 135, 162, 180 -> 22, 27, 32, 36 px;
     * the apex column 60, 72.5, 80, 85 -> 12, 15, 16, 17 px; the apex
     * 120, 120, 144, 160 units up -> rows 76, 76, 71, 68 */
    static const double weights[] = { 400, 650, 800, 900 };
    static const int right[] = { 22, 27, 32, 36 }, apex[] = { 12, 15, 16, 17 };
    static const int apex_top[] = { 76, 76, 71, 68 };
    for (int i = 0; i < 4; i++)
        check_weight(font, weights[i], right[i], apex[i], apex_top[i]);
    /* the named instance (Black, wght 900) */
    CHECK(fdk_font_set_named_instance(font, 0), "the named instance is set");
    check_weight(font, 900, 36, 17, 68);
    fdk_font_destroy(font);

    if (data) {
        /* a static CFF2 font: without fvar every blend is its operands */
        int hits = 0;
        uint8_t *copy = patched(data, size, (const uint8_t *)"fvar", (const uint8_t *)"fvaX", 4,
                                &hits);
        CHECK(copy && hits == 1, "the fvar tag is renamed (%d hits)", hits);
        if (copy) {
            fdk_font *s = fdk_font_load_mem(copy, size, 0, 200);
            CHECK(s, "the static CFF2 font loads: %s", fdk_last_error());
            if (s) {
                ink e = draw(s, "\xEE\x84\x80"), p = draw(s, "\xEE\x84\x81");
                ink q = draw(s, "\xEE\x84\x82");
                CHECK(e.any && abs(e.r - 22) <= 1 && p.any && abs(p.top_centre - 12) <= 1 &&
                          q.any && abs(q.top_centre - 12) <= 1,
                      "the static CFF2 font draws the default outlines (right %d, apex %d and %d)",
                      e.r, p.top_centre, q.top_centre);
                CHECK(!fdk_font_variation_axes(s, NULL, 0), "no axes without fvar");
                fdk_font_destroy(s);
            }
            free(copy);
        }
        /* a blend whose count is five where one operand is blended: the
         * rectangle is not drawn, the triangle still is */
        const uint8_t from[2] = { 139 + 1, 0x10 }, to[2] = { 139 + 5, 0x10 };
        copy = patched(data, size, from, to, 2, &hits);
        CHECK(copy && hits >= 1, "the blend counts are found (%d hits)", hits);
        if (copy) {
            fdk_font *b = fdk_font_load_mem(copy, size, 0, 200);
            CHECK(b, "the font with a bad blend loads: %s", fdk_last_error());
            if (b) {
                ink e = draw(b, "\xEE\x84\x80"), p = draw(b, "\xEE\x84\x81");
                CHECK(!e.any, "the glyph with the bad blend draws nothing (ink %d..%d)", e.l,
                      e.r);
                CHECK(p.any && abs(p.top_centre - 12) <= 1,
                      "the other glyph still draws (apex %d)", p.top_centre);
                fdk_font_destroy(b);
            }
            free(copy);
        }
        free(data);
    }
    printf(fails ? "cff2_regression: %d failure(s)\n"
                 : "cff2_regression: all checks passed (%d skipped)\n",
           fails ? fails : skipped);
    return fails ? 1 : 0;
}

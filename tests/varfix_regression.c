/*
 * varfix_regression — a variable font whose tuples name only some
 * points (tests/gen_varfont_fixture.py): the deltas of the unnamed
 * points are inferred from the named points of their contour and the
 * original coordinates. A midpoint on a moving edge moves with the
 * edge (no notch), and an apex between two named base points moves to
 * where its x lies between theirs. Checked at the default, the
 * extreme and an intermediate weight, pixel by pixel. A copy whose
 * rectangle carries a left side bearing that differs from its box
 * draws from the bearing, as libharfbuzz places it.
 */
#include <fdk/fdk.h>

#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_VARFIX_FIXTURE
#define FDK_VARFIX_FIXTURE "build/varfix_fixture.ttf"
#endif

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("varfix_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

/* the ink of a canvas: its column and row extents, the centre column of
 * the ink in its top row (the apex of the triangle), and the rightmost
 * ink of the row through the rectangle's right-edge midpoint */
typedef struct {
    int l, r, t, b, any;
    int top_centre;
    int row_right;
} ink;

static ink ink_of(fdk_canvas *cv, int w, int h)
{
    ink k = { 9999, -1, 9999, -1, 0, 0, -1 };
    int top_sum = 0, top_n = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (fdk_color_r(fdk_canvas_pixels(cv)[y * w + x]) < 128) {
                if (x < k.l)
                    k.l = x;
                if (x > k.r)
                    k.r = x;
                if (y < k.t)
                    k.t = y;
                if (y > k.b)
                    k.b = y;
                k.any = 1;
                if (y == 90 && x > k.row_right)
                    k.row_right = x;
                if (y < k.t) { /* the top row so far: restart its centre */
                    k.t = y;
                    top_sum = top_n = 0;
                }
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

/* the offset of a table of the fixture's file */
static uint32_t table_at(const uint8_t *data, size_t size, const char *tag)
{
    if (size < 12)
        return 0;
    uint32_t n = (uint32_t)data[4] << 8 | data[5];
    for (uint32_t i = 0; i < n && 12 + 16 * i + 16 <= size; i++) {
        const uint8_t *e = data + 12 + 16 * i;
        if (!memcmp(e, tag, 4))
            return (uint32_t)e[8] << 24 | (uint32_t)e[9] << 16 | (uint32_t)e[10] << 8 | e[11];
    }
    return 0;
}

/* a glyph is placed by its left side bearing: a copy of the fixture whose
 * rectangle has the bearing 20 (its box starts at 10) draws the ink from
 * 20 units, as libharfbuzz does */
static void check_bearing(void)
{
    size_t size = 0;
    uint8_t *data = hbref_read(FDK_VARFIX_FIXTURE, &size);
    CHECK(data, "the fixture reads");
    uint32_t hmtx = table_at(data, size, "hmtx");
    CHECK(hmtx && hmtx + 8 <= size, "the hmtx table is found at %u", hmtx);
    if (!hmtx)
        return;
    data[hmtx + 7] = 20; /* the bearing of gid 1 (the high byte stays 0) */
    fdk_font *b = fdk_font_load_mem(data, size, 0, 200);
    CHECK(b, "the font with the bearing 20 loads: %s", fdk_last_error());
    if (b) {
        ink e = draw(b, "\xEE\x84\x80");
        CHECK(e.any && abs(e.l - 4) <= 1 && abs(e.r - 24) <= 1,
              "with the bearing 20 the rectangle spans %d..%d px (4..24 expected)", e.l, e.r);
        fdk_font_destroy(b);
    }
    /* libharfbuzz's extents of the same glyph (26.6 px) */
    static double wght = 400;
    int32_t ext[4];
    if (!hbref_glyph_extents(FDK_VARFIX_FIXTURE, 0, 200, &wght, 1, 1, ext)) {
        free(data);
        return;
    }
    CHECK(FDK_26_6_ROUND(ext[0]) == 2 && abs(FDK_26_6_ROUND(ext[0] + ext[2]) - 22) <= 1,
          "libharfbuzz places the fixture's rectangle at %d..%d px (2..22 expected)",
          FDK_26_6_ROUND(ext[0]), FDK_26_6_ROUND(ext[0] + ext[2]));
    free(data);
}

int main(void)
{
    fdk_font *f = fdk_font_load_px(FDK_VARFIX_FIXTURE, 0, 200); /* 0.2 px per unit */
    if (!f) {
        printf("varfix_regression: FAIL the fixture does not load: %s\n", fdk_last_error());
        return 1;
    }
    static const double weights[] = { 400, 650, 900 };
    /* the rectangle's right edge in units: 110, 135, 160 -> 22, 27, 32 px;
     * the triangle's apex x: 60, 72.5, 85 -> 12, 15, 17 px */
    static const int right[] = { 22, 27, 32 };
    static const int apex[] = { 12, 15, 17 };
    for (int i = 0; i < 3; i++) {
        CHECK(fdk_font_set_variation(f, FDK_OT_TAG('w', 'g', 'h', 't'), weights[i]),
              "wght %g is set", weights[i]);
        ink e = draw(f, "\xEE\x84\x80"); /* U+E100: the edge */
        ink p = draw(f, "\xEE\x84\x81"); /* U+E101: the peak */
        CHECK(e.any && abs(e.l - 2) <= 1 && abs(e.r - right[i]) <= 1,
              "wght %g: the rectangle spans %d..%d px (2..%d expected)", weights[i], e.l, e.r,
              right[i]);
        /* the midpoint of the right edge moved with it: the edge's
         * column is inked at the row through the midpoint (no notch) */
        CHECK(e.row_right >= right[i] - 1,
              "wght %g: the edge's midpoint follows the edge (row 90 reaches %d, %d expected)",
              weights[i], e.row_right, right[i]);
        CHECK(p.any && abs(p.top_centre - apex[i]) <= 1,
              "wght %g: the apex is at column %d (%d expected)", weights[i], p.top_centre,
              apex[i]);
    }
    /* the named instance of the fixture (Black, wght 900) draws the same
     * as the coordinate set by hand */
    fdk_named_instance inst;
    int n_inst = fdk_font_named_instances(f, &inst, 1);
    CHECK(n_inst == 1 && strcmp(inst.name, "Black") == 0 && inst.n_coords == 1
              && inst.tags[0] == FDK_OT_TAG('w', 'g', 'h', 't') && inst.values[0] == 900,
          "the named instance is Black at wght 900 (got %d: %s)", n_inst,
          n_inst == 1 ? inst.name : "-");
    CHECK(fdk_font_set_named_instance(f, 0) && fdk_font_variation(f, FDK_OT_TAG('w', 'g', 'h', 't')) == 900,
          "setting the named instance sets wght 900");
    ink e = draw(f, "\xEE\x84\x80"), p = draw(f, "\xEE\x84\x81");
    CHECK(e.any && abs(e.r - 32) <= 1 && p.any && abs(p.top_centre - 17) <= 1,
          "the named instance draws like wght 900 (right %d, apex %d)", e.r, p.top_centre);
    fdk_font_destroy(f);
    check_bearing();
    printf(fails ? "varfix_regression: %d failure(s)\n" : "varfix_regression: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}

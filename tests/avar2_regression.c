/*
 * avar2_regression — the version 2 avar table: after the version 1
 * segment maps, a variation store adds a delta to each normalized
 * coordinate, evaluated at the mapped coordinates. The generated
 * fixture (tests/gen_varfont_fixture.py --avar2) is the sparse-gvar
 * fixture of varfix_regression with an avar table whose store pulls the
 * coordinate a quarter of the way back to the default (n becomes
 * 0.75 n). The ink at a weight is checked against the plain fixture at
 * the equivalent weight, against hand-computed edges and against
 * libharfbuzz's glyph extents at the same coordinates (fontTools'
 * renormalizeLocation gives the same coordinates); the named instance
 * and four damaged copies of the table (no store, a zero delta, an
 * index map naming a missing delta set, a wrong axis count) draw like
 * the plain font.
 */
#include <fdk/fdk.h>

#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_AVAR2_FIXTURE
#define FDK_AVAR2_FIXTURE "build/avar2_fixture.ttf"
#endif
#ifndef FDK_PLAIN_FIXTURE
#define FDK_PLAIN_FIXTURE "build/varfix_fixture.ttf"
#endif

static int fails, skipped;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fails++;                                                       \
            printf("avar2_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

/* any ink darker than the background */
#define INK_R 250

/* the ink of a drawn glyph */
typedef struct {
    int l, r, t, b, any;
} ink;

static ink ink_of(fdk_canvas *cv, int w, int h)
{
    ink k = { 9999, -1, 9999, -1, 0 };
    const fdk_color *px = fdk_canvas_pixels(cv);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (fdk_color_r(px[y * w + x]) < INK_R) {
                if (x < k.l)
                    k.l = x;
                if (x > k.r)
                    k.r = x;
                if (y < k.t)
                    k.t = y;
                if (y > k.b)
                    k.b = y;
                k.any = 1;
            }
    return k;
}

static ink draw(fdk_font *f, const char *text)
{
    fdk_canvas *cv = fdk_canvas_create(64, 128);
    ink k = { 0, 0, 0, 0, 0 };
    if (!cv)
        return k;
    fdk_canvas_clear(cv, 0xFFFFFFFF);
    fdk_canvas_draw_text(cv, f, 0, 100, text, -1, 0xFF000000);
    k = ink_of(cv, 64, 128);
    fdk_canvas_destroy(cv);
    return k;
}

static int same_ink(ink a, ink b)
{
    return a.any && b.any && abs(a.l - b.l) <= 1 && abs(a.r - b.r) <= 1 &&
           abs(a.t - b.t) <= 1 && abs(a.b - b.b) <= 1;
}

/* the ink of both glyphs of a font at a weight */
static void at_weight(fdk_font *f, double wght, ink *edge, ink *peak)
{
    fdk_font_set_variation(f, FDK_OT_TAG('w', 'g', 'h', 't'), wght);
    *edge = draw(f, "\xEE\x84\x80");  /* U+E100 */
    *peak = draw(f, "\xEE\x84\x81");  /* U+E101 */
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

int main(void)
{
    size_t size = 0, plain_size = 0;
    uint8_t *data = hbref_read(FDK_AVAR2_FIXTURE, &size);
    uint8_t *plain_data = hbref_read(FDK_PLAIN_FIXTURE, &plain_size);
    CHECK(data && plain_data, "the fixtures read");
    fdk_font *font = fdk_font_load_mem(data, size, 0, 200);
    fdk_font *plain = fdk_font_load_mem(plain_data, plain_size, 0, 200);
    CHECK(font && plain, "the fixtures load: %s", fdk_last_error());
    if (!font || !plain)
        return 1;
    fdk_variation_axis axis[2];
    CHECK(fdk_font_variation_axes(font, axis, 2) == 1 && axis[0].tag == FDK_OT_TAG('w', 'g', 'h', 't'),
          "the avar2 font has one axis");

    /* the right edge of both glyphs in units: 110 + 50 x 0.75 n at n =
     * 0.2, 0.5, 0.8 and 1 -> 117.5, 128.75, 140, 147.5 -> 23.5, 25.75,
     * 28, 29.5 px; the plain font at the equivalent weight (400 + 0.75
     * (wght - 400)) draws the same */
    static const double weights[] = { 500, 650, 800, 900 };
    static const double right[] = { 23.5, 25.75, 28, 29.5 };
    for (int i = 0; i < 4; i++) {
        ink e, p, pe, pp;
        at_weight(font, weights[i], &e, &p);
        at_weight(plain, 400 + 0.75 * (weights[i] - 400), &pe, &pp);
        CHECK(e.any && abs(e.r - (int)(right[i] + 0.5)) <= 1,
              "wght %g: the rectangle's right edge is %d px (%.2f expected)", weights[i], e.r,
              right[i]);
        CHECK(same_ink(e, pe) && same_ink(p, pp),
              "wght %g: the ink matches the plain font at the equivalent weight "
              "(edge %d..%d against %d..%d, peak rows %d..%d against %d..%d)",
              weights[i], e.l, e.r, pe.l, pe.r, p.t, p.b, pp.t, pp.b);
        /* libharfbuzz's extents of the rectangle at the same coordinates
         * (26.6 px, y up): x_bearing + width is the right edge */
        int32_t ext[4];
        if (hbref_glyph_extents(FDK_AVAR2_FIXTURE, 0, 200, &weights[i], 1, 1, ext))
            CHECK(abs(FDK_26_6_ROUND(ext[0] + ext[2]) - (int)(right[i] + 0.5)) <= 1,
                  "wght %g: the right edge is %d px, libharfbuzz %d", weights[i],
                  (int)(right[i] + 0.5), FDK_26_6_ROUND(ext[0] + ext[2]));
        else
            skipped++;
    }
    /* the plain font at the same weights is wider: 110 + 50 n */
    ink e;
    at_weight(plain, 500, &e, &(ink){ 0 });
    CHECK(e.any && abs(e.r - 24) <= 1, "the plain font at 500 reaches %d px (24)", e.r);
    /* the named instance (Black, 900): the avar2 font at 900 */
    ink i900, p900, named, np;
    at_weight(font, 900, &i900, &p900);
    CHECK(fdk_font_set_named_instance(font, 0), "the named instance is set");
    named = draw(font, "\xEE\x84\x80"), np = draw(font, "\xEE\x84\x81");
    CHECK(same_ink(named, i900) && same_ink(np, p900),
          "the named instance draws like wght 900 (right edge %d against %d)", named.r,
          i900.r);

    /* the damaged copies (the table's layout: the header of 8 bytes, the
     * segment map of 14, the two offsets, the index map of 8, the store
     * of 32): the store's offset, the delta row, the index map's entry
     * and the axis count */
    uint32_t avar = table_at(data, size, "avar");
    CHECK(avar && avar + 70 <= size, "the avar table is found at %u", avar);
    if (avar && avar + 70 <= size) {
        static const struct {
            const char *what;
            uint32_t at, size;
            uint32_t from, to;
        } damage[] = {
            { "no store", 26, 4, 38, 0 },            /* the store's offset */
            { "a zero delta", 68, 2, 0xF000, 0 },    /* the delta row */
            { "a missing delta set", 34, 4, 0, 3 },  /* the index map's entry */
            { "a wrong axis count", 6, 2, 1, 2 },    /* the table's axis count */
        };
        for (size_t d = 0; d < sizeof(damage) / sizeof(damage[0]); d++) {
            uint8_t copy[4096];
            if (size > sizeof(copy))
                continue;
            memcpy(copy, data, size);
            uint8_t *p = copy + avar + damage[d].at;
            uint32_t got = 0;
            for (uint32_t b = 0; b < damage[d].size; b++)
                got = got << 8 | p[b];
            CHECK(got == damage[d].from, "%s: the bytes are as generated (%x)", damage[d].what,
                  got);
            for (uint32_t v = damage[d].to, b = damage[d].size; b > 0; b--, v >>= 8)
                p[b - 1] = (uint8_t)v;
            fdk_font *f = fdk_font_load_mem(copy, size, 0, 200);
            CHECK(f, "%s: the font loads: %s", damage[d].what, fdk_last_error());
            if (!f)
                continue;
            ink de, dp;
            at_weight(f, 500, &de, &dp);
            CHECK(de.any && abs(de.r - 24) <= 1,
                  "%s: at 500 the right edge is %d px (24, the plain font's)", damage[d].what,
                  de.r);
            at_weight(f, 900, &de, &dp);
            CHECK(de.any && abs(de.r - 32) <= 1,
                  "%s: at 900 the right edge is %d px (32, the plain font's)", damage[d].what,
                  de.r);
            fdk_font_destroy(f);
        }
    }
    fdk_font_destroy(font);
    fdk_font_destroy(plain);
    free(data);
    free(plain_data);
    printf(fails ? "avar2_regression: %d failure(s)\n"
                 : "avar2_regression: all checks passed (%d skipped)\n",
           fails ? fails : skipped);
    return fails ? 1 : 0;
}

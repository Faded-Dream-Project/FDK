/*
 * vvar_regression — vertical metrics with variations: vmtx (through
 * vhea's count of long metrics), VORG and the VVAR deltas of the advance
 * heights, the top side bearings and the vertical origins, on a generated
 * font (tests/gen_vvar_font.py, two axes, two data subtables, three
 * regions). Every glyph's vertical advance and origin is compared with
 * libharfbuzz's at six coordinates (tests/hbref.h, when the library is
 * installed), with hand-computed values at a few of them, and with the
 * fallbacks HarfBuzz uses: no VORG (the glyph's top and its top side
 * bearing), no long metrics in vmtx, no vmtx at all (the horizontal
 * extents), each on a copy of the fixture patched in memory.
 */
#include "fdk_font.h"
#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_VVAR_FIXTURE
#define FDK_VVAR_FIXTURE "build/vvar.ttf"
#endif

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("vvar_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

static uint32_t table_at(const uint8_t *data, size_t size, uint32_t tag)
{
    if (size < 12)
        return 0;
    uint16_t n = fdk__be_u16(data + 4);
    if (12 + 16u * n > size)
        return 0;
    for (uint16_t i = 0; i < n; i++) {
        const uint8_t *e = data + 12 + 16 * i;
        if (fdk__be_u32(e) == tag)
            return 12 + 16u * i;
    }
    return 0;
}

/* a copy of the font without the table `tag` (its directory entry
 * blanked), or with a 16-bit field of a table overwritten */
static uint8_t *patched(const uint8_t *data, size_t size, uint32_t tag, int field, uint16_t value)
{
    uint8_t *copy = malloc(size);
    if (!copy)
        return NULL;
    memcpy(copy, data, size);
    uint32_t at = table_at(copy, size, tag);
    if (!at) {
        free(copy);
        return NULL;
    }
    if (field < 0) {
        copy[at] = copy[at + 1] = copy[at + 2] = copy[at + 3] = 0; /* no such tag */
    } else {
        uint32_t off = fdk__be_u32(copy + at + 8);
        if (off + 2 * (uint32_t)field + 2 > size) {
            free(copy);
            return NULL;
        }
        copy[off + 2 * field] = (uint8_t)(value >> 8);
        copy[off + 2 * field + 1] = (uint8_t)value;
    }
    return copy;
}

static void set_coords(fdk_font *f, double wght, double wdth)
{
    fdk_font_set_variation(f, FDK_OT_TAG('w', 'g', 'h', 't'), wght);
    fdk_font_set_variation(f, FDK_OT_TAG('w', 'd', 't', 'h'), wdth);
}

static const double coords[][2] = {
    { 400, 100 }, { 700, 100 }, { 900, 100 }, { 400, 75 }, { 650, 82.5 }, { 900, 75 },
};

/* FDK's and HarfBuzz's vertical advance and origin of every glyph at
 * every coordinate */
static void compare(fdk_font *f, const uint8_t *data, size_t size, double px, const char *what)
{
    for (size_t c = 0; c < sizeof coords / sizeof coords[0]; c++) {
        set_coords(f, coords[c][0], coords[c][1]);
        void *hb = hbref_font_data(data, size, 0, px, coords[c], 2);
        if (!hb || !hbref_state.api.v_advance || !hbref_state.api.v_origin)
            continue; /* no reference installed: the hand-computed values above */
        for (uint32_t gid = 0; gid < 5; gid++) { /* the fixture has five glyphs */
            int adv = fdk__font_v_advance_266(f, gid), x = 0;
            int y = fdk__font_v_origin_266(f, gid, &x);
            int32_t hx = 0, hy = 0;
            int32_t hadv = hbref_state.api.v_advance(hb, gid);
            hbref_state.api.v_origin(hb, gid, &hx, &hy);
            CHECK(adv == hadv, "%s gid %u at (%g, %g): advance %d, HarfBuzz %d", what, gid,
                  coords[c][0], coords[c][1], adv, hadv);
            CHECK(x == hx && y == hy, "%s gid %u at (%g, %g): origin (%d, %d), HarfBuzz (%d, %d)",
                  what, gid, coords[c][0], coords[c][1], x, y, hx, hy);
        }
    }
}

int main(void)
{
    size_t size = 0;
    uint8_t *data = hbref_read(FDK_VVAR_FIXTURE, &size);
    if (!data) {
        printf("vvar_regression: cannot read " FDK_VVAR_FIXTURE "\n");
        return 1;
    }
    fdk_font *f = fdk_font_load_mem(data, size, 0, 20);
    if (!f) {
        printf("vvar_regression: cannot load the fixture: %s\n", fdk_last_error());
        return 1;
    }
    fdk_variation_axis axes[4];
    CHECK(fdk_font_variation_axes(f, axes, 4) == 2, "two axes");
    set_coords(f, 400, 100);
    /* the hand-computed values at the default (20 px: 1.28 units to a pixel) */
    {
        int x = 0, y = 0;
        CHECK(fdk__font_v_advance_266(f, 1) == -1280, "gid 1: advance %d", fdk__font_v_advance_266(f, 1));
        CHECK(fdk__font_v_advance_266(f, 2) == -1408, "gid 2: advance %d", fdk__font_v_advance_266(f, 2));
        /* glyphs past the long metrics take the last long advance */
        CHECK(fdk__font_v_advance_266(f, 3) == -1408 && fdk__font_v_advance_266(f, 4) == -1408,
              "gids 3 and 4: the last long advance");
        y = fdk__font_v_origin_266(f, 1, &x);
        CHECK(y == 1126 && x == 384, "gid 1: origin (%d, %d)", x, y);
        y = fdk__font_v_origin_266(f, 2, &x);
        CHECK(y == 1152 && x == 448, "gid 2 (a VORG pair): origin (%d, %d)", x, y);
        y = fdk__font_v_origin_266(f, 4, &x);
        CHECK(y == 1126 && x == 576, "gid 4 (the default origin): origin (%d, %d)", x, y);
        /* wght 900: the advances of glyphs 1 and 3 move, the origin of glyph 1 */
        set_coords(f, 900, 100);
        CHECK(fdk__font_v_advance_266(f, 1) == -1536, "wght 900, gid 1: advance %d",
              fdk__font_v_advance_266(f, 1));
        CHECK(fdk__font_v_advance_266(f, 3) == -1280, "wght 900, gid 3: advance %d",
              fdk__font_v_advance_266(f, 3));
        CHECK(fdk__font_v_advance_266(f, 4) == -1408, "wght 900, gid 4 (the shared region alone): advance %d",
              fdk__font_v_advance_266(f, 4));
        y = fdk__font_v_origin_266(f, 1, &x);
        CHECK(y == 1062 && x == 448, "wght 900, gid 1: origin (%d, %d)", x, y);
        /* wdth 75: glyph 2's advance and origin, and glyph 4's shared region */
        set_coords(f, 400, 75);
        CHECK(fdk__font_v_advance_266(f, 2) == -1792, "wdth 75, gid 2: advance %d",
              fdk__font_v_advance_266(f, 2));
        CHECK(fdk__font_v_advance_266(f, 4) == -1408, "wdth 75, gid 4: advance %d",
              fdk__font_v_advance_266(f, 4));
        y = fdk__font_v_origin_266(f, 2, &x);
        CHECK(y == 1203 && x == 486, "wdth 75, gid 2: origin (%d, %d)", x, y);
        /* both: the shared region gives glyph 4 its delta */
        set_coords(f, 900, 75);
        CHECK(fdk__font_v_advance_266(f, 4) == -1472, "wght 900 and wdth 75, gid 4: advance %d",
              fdk__font_v_advance_266(f, 4));
        /* gid 1: the weight's region and the shared one both apply */
        CHECK(fdk__font_v_advance_266(f, 1) == -1792, "wght 900 and wdth 75, gid 1: advance %d",
              fdk__font_v_advance_266(f, 1));
        /* halfway: the region's scalar scales the delta */
        set_coords(f, 650, 100);
        CHECK(fdk__font_v_advance_266(f, 1) == -1408, "wght 650, gid 1: advance %d",
              fdk__font_v_advance_266(f, 1));
    }
    compare(f, data, size, 20, "the fixture");
    fdk_font_destroy(f);
    fdk_font *small = fdk_font_load_mem(data, size, 0, 13);
    CHECK(small != NULL, "the fixture at 13 px");
    if (small)
        compare(small, data, size, 13, "the fixture at 13 px");
    fdk_font_destroy(small);

    /* no VORG: the glyph's top (its extent) and its top side bearing */
    {
        uint8_t *copy = patched(data, size, 0x564F5247u /* VORG */, -1, 0);
        CHECK(copy != NULL, "a copy without VORG");
        fdk_font *g = copy ? fdk_font_load_mem(copy, size, 0, 20) : NULL;
        CHECK(g != NULL, "the copy loads");
        if (g) {
            int x = 0;
            set_coords(g, 400, 100);
            int y = fdk__font_v_origin_266(g, 1, &x);
            CHECK(y == 896 + 128, "without VORG, gid 1: origin %d (top 896, tsb 128)", y);
            y = fdk__font_v_origin_266(g, 2, &x);
            CHECK(y == 1024 + 256, "without VORG, gid 2: origin %d", y);
            y = fdk__font_v_origin_266(g, 3, &x);
            CHECK(y == 1152 + 64, "without VORG, gid 3 (a short tsb): origin %d", y);
            set_coords(g, 900, 100);
            y = fdk__font_v_origin_266(g, 1, &x);
            CHECK(y == 896 + 141, "without VORG at wght 900, gid 1: origin %d (tsb +10)", y);
            compare(g, copy, size, 20, "without VORG");
            fdk_font_destroy(g);
        }
        free(copy);
    }
    /* no long metrics: every advance is half the em */
    {
        /* vhea's numberOfLongVerMetrics is its 16-bit field 17 */
        uint8_t *copy = patched(data, size, 0x76686561u /* vhea */, 17, 0);
        CHECK(copy != NULL, "a copy without long metrics");
        fdk_font *g = copy ? fdk_font_load_mem(copy, size, 0, 20) : NULL;
        CHECK(g != NULL, "the copy loads");
        if (g) {
            set_coords(g, 400, 100);
            CHECK(fdk__font_v_advance_266(g, 2) == -640, "without long metrics, gid 2: advance %d",
                  fdk__font_v_advance_266(g, 2));
            compare(g, copy, size, 20, "without long metrics");
            fdk_font_destroy(g);
        }
        free(copy);
    }
    /* no vmtx (and no VORG): the horizontal extents' height and the
     * ascender */
    {
        uint8_t *copy = patched(data, size, 0x766D7478u /* vmtx */, -1, 0);
        uint8_t *both = copy ? patched(copy, size, 0x564F5247u /* VORG */, -1, 0) : NULL;
        free(copy);
        copy = both;
        CHECK(copy != NULL, "a copy without vmtx or VORG");
        fdk_font *g = copy ? fdk_font_load_mem(copy, size, 0, 20) : NULL;
        CHECK(g != NULL, "the copy loads");
        if (g) {
            int x = 0, y = 0;
            set_coords(g, 400, 100);
            CHECK(fdk__font_v_advance_266(g, 2) == -(1024 + 256), "without vmtx, gid 2: advance %d",
                  fdk__font_v_advance_266(g, 2));
            y = fdk__font_v_origin_266(g, 2, &x);
            CHECK(y == 1024, "without vmtx, gid 2: origin %d (the ascender)", y);
            compare(g, copy, size, 20, "without vmtx or VORG");
            fdk_font_destroy(g);
        }
        free(copy);
    }
    free(data);
    int skipped = hbref_state.lib ? 0 : 1;
    printf("vvar_regression: %s%s\n", fails ? "FAILED" : "all checks passed",
           skipped ? " (libharfbuzz not installed: the reference skipped)" : "");
    return fails ? 1 : 0;
}

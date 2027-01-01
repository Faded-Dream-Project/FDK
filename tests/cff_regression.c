/*
 * cff_regression — the Type 2 charstring interpreter on the generated
 * fixture (tests/gen_cff_fixture.py: an OpenType font whose 'CFF' table
 * is written by hand), every point of every glyph against the values the
 * charstrings spell out:
 *
 *  - shortint operands (the 28 opcode) and the 16.16 fixed form (255),
 *    positive and negative
 *  - hvcurveto with its optional fifth argument (the end point leaves
 *    the vertical) and vhcurveto without it
 *  - hhcurveto and vvcurveto with an odd argument count (the first
 *    argument moves the first control point on the other axis)
 *  - rcurveline (curves, then a line) and rlinecurve (lines, then a
 *    curve)
 *  - a subroutine that takes the width and declares six stems, three
 *    more stems in the charstring, then a hint mask of two bytes for
 *    the nine: the hint count spans the subroutine, so a one-byte mask
 *    would leave the second byte in the stream and derange the outline
 *
 * The glyph extents (the control box) go through libharfbuzz's extents
 * when its library loads (tests/hbref.h).
 *
 * The CID-keyed fixture (gen_cff_fixture.py --cid) then loads: its font
 * DICT 1 keeps its Subrs INDEX 200 bytes past the end of its private
 * DICT, where real CID-keyed fonts keep theirs (the offset is relative
 * to the DICT's start and is not bounded by the DICT's size). A binder
 * that bounds it by the DICT's size rejects every font DICT that has
 * subrs and the whole font draws nothing, as Noto Sans CJK did.
 */
#include <fdk/fdk.h>

#include "fdk_font.h"
#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_CFF_FIXTURE
#define FDK_CFF_FIXTURE "build/cff_fixture.otf"
#endif
#ifndef FDK_CFF_CID_FIXTURE
#define FDK_CFF_CID_FIXTURE "build/cff_cid_fixture.otf"
#endif

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("cff_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

typedef struct {
    double x, y;
    bool on;
} point;

#define ON(x, y) { x, y, true }
#define OFF(x, y) { x, y, false }

static fdk_sfnt sf;
static uint8_t *data;
static const char *fixture;

static void load(const char *path)
{
    fixture = path;
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        printf("cff_regression: FAIL %s does not open\n", path);
        exit(1);
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    data = malloc((size_t)size);
    if (!data || fread(data, 1, (size_t)size, fp) != (size_t)size) {
        printf("cff_regression: FAIL %s does not read\n", path);
        exit(1);
    }
    fclose(fp);
    if (fdk__sfnt_parse(&sf, data, (size_t)size, 0) != 0) {
        printf("cff_regression: FAIL %s does not parse\n", path);
        exit(1);
    }
}

/* the outline of `gid` against the points, one contour, and against
 * HarfBuzz's control box (26.6 px at 1000 px: one font unit) */
static void outline(int gid, const char *what, const point *p, int n)
{
    fdk_outline o;
    memset(&o, 0, sizeof o);
    CHECK(fdk__outline_load(&sf, (uint16_t)gid, &o), "%s: the outline loads", what);
    CHECK(o.n == 1, "%s: one contour (got %d)", what, o.n);
    CHECK(o.cubic, "%s: cubic runs", what);
    if (o.n != 1) {
        fdk__outline_free(&o);
        return;
    }
    CHECK(o.c[0].n == n, "%s: %d points (got %d)", what, n, o.c[0].n);
    for (int i = 0; i < n && i < o.c[0].n; i++)
        CHECK(o.c[0].pts[i].x == p[i].x && o.c[0].pts[i].y == p[i].y && o.c[0].pts[i].on == p[i].on,
              "%s point %d: (%g, %g) %s (want (%g, %g) %s)", what, i, o.c[0].pts[i].x,
              o.c[0].pts[i].y, o.c[0].pts[i].on ? "on" : "off", p[i].x, p[i].y,
              p[i].on ? "on" : "off");
    fdk__outline_free(&o);

    int ext[4];
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (int i = 0; i < n; i++) {
        if (p[i].x < x0)
            x0 = p[i].x;
        if (p[i].x > x1)
            x1 = p[i].x;
        if (p[i].y < y0)
            y0 = p[i].y;
        if (p[i].y > y1)
            y1 = p[i].y;
    }
    if (hbref_glyph_extents(fixture, 0, 1000, NULL, 0, gid, ext)) {
        CHECK(ext[0] == (int)x0 * 64 && ext[2] == (int)(x1 - x0) * 64 && ext[1] == (int)y1 * 64 &&
                  ext[3] == (int)(y0 - y1) * 64,
              "%s: extents (%d, %d, %d, %d) against HarfBuzz's (%d, %d, %d, %d)", what, ext[0],
              ext[1], ext[2], ext[3], (int)x0 * 64, (int)y1 * 64, (int)(x1 - x0) * 64,
              (int)(y0 - y1) * 64);
    }
}

/* the CID-keyed fixture through the public API too: its three mapped
 * characters draw ink at a size where the square is a few hundredths
 * of the canvas */
static void cid_ink(void)
{
    fdk_font *font = fdk_font_load_px(FDK_CFF_CID_FIXTURE, 0, 64);
    if (!font) {
        CHECK(false, "the CID-keyed font loads (%s)", fdk_last_error());
        return;
    }
    for (uint32_t cp = 0xE101; cp <= 0xE103; cp++) {
        char utf8[4] = { (char)0xEE, (char)0x84, (char)(0x80 + (cp - 0xE100)), 0 };
        fdk_canvas *cv = fdk_canvas_create(80, 80);
        fdk_canvas_clear(cv, 0xFFFFFFFF);
        fdk_canvas_draw_text(cv, font, 4, 60, utf8, 3, 0xFF000000);
        int ink = 0;
        const fdk_color *px = fdk_canvas_pixels(cv);
        for (int i = 0; i < 80 * 80; i++)
            if ((px[i] & 0xFFFFFF) != 0xFFFFFF)
                ink++;
        /* a 400-unit square at 64 px: about 26 x 26 pixels of ink */
        CHECK(ink > 500 && ink < 900, "U+%04X of the CID-keyed font draws a square (%d ink pixels)",
              cp, ink);
        fdk_canvas_destroy(cv);
    }
    fdk_font_destroy(font);
}

int main(void)
{
    load(FDK_CFF_FIXTURE);
    CHECK(sf.num_glyphs == 6, "six glyphs (got %u)", sf.num_glyphs);
    for (uint32_t cp = 0xE101; cp <= 0xE105; cp++)
        CHECK(fdk__cmap_lookup(&sf, cp) == cp - 0xE100, "U+%04X maps to glyph %u", cp,
              cp - 0xE100);

    /* shortint and fixed operands */
    outline(1, "nums", (point[]){ ON(100, -100), ON(500, -100), ON(500, 400), ON(100, 400) }, 4);

    /* hvcurveto with the fifth argument, vhcurveto without */
    outline(2, "hvvh",
            (point[]){ ON(100, 100), OFF(200, 100), OFF(250, 200), ON(290, 300), OFF(290, 350),
                       OFF(190, 400), ON(90, 400) },
            7);

    /* hhcurveto and vvcurveto with an odd argument count */
    outline(3, "hhvv",
            (point[]){ ON(100, 100), OFF(140, 120), OFF(200, 150), ON(240, 150), OFF(250, 180),
                       OFF(270, 150), ON(270, 200) },
            7);

    /* rcurveline (two curves, a line) and rlinecurve (two lines, a curve) */
    outline(4, "cl",
            (point[]){ ON(100, 100), OFF(150, 150), OFF(200, 250), ON(300, 350), OFF(300, 250),
                       OFF(200, 250), ON(100, 150), ON(50, 150), ON(50, 200), ON(100, 200),
                       OFF(50, 150), OFF(50, 150), ON(50, 200) },
            13);

    /* the width and six stems in the subroutine, three in the charstring,
     * a two-byte mask for the nine */
    outline(5, "hints", (point[]){ ON(100, 100), ON(300, 100), ON(300, 300), ON(100, 300) }, 4);

    /* the CID-keyed font: the private DICT's Subrs lie past its end */
    fdk__cff_done(&sf);
    free(data);
    load(FDK_CFF_CID_FIXTURE);
    CHECK(sf.num_glyphs == 4, "the CID-keyed font has four glyphs (got %u)", sf.num_glyphs);
    for (uint32_t cp = 0xE101; cp <= 0xE103; cp++)
        CHECK(fdk__cmap_lookup(&sf, cp) == cp - 0xE100, "CID font: U+%04X maps to glyph %u", cp,
              cp - 0xE100);
    /* font DICT 0, which has no subrs */
    outline(1, "cid direct", (point[]){ ON(50, 50), ON(450, 50), ON(450, 450), ON(50, 450) }, 4);
    /* font DICT 1: its subr 0, 200 bytes past the private DICT's end */
    outline(2, "cid subr", (point[]){ ON(50, 50), ON(450, 50), ON(450, 450), ON(50, 450) }, 4);
    /* font DICT 1: subr 1 moves the pen and calls subr 0 */
    outline(3, "cid nested", (point[]){ ON(100, 100), ON(500, 100), ON(500, 500), ON(100, 500) }, 4);
    {
        fdk_outline o;
        memset(&o, 0, sizeof o);
        CHECK(fdk__outline_load(&sf, 0, &o) && o.n == 0, "CID font: notdef is empty");
        fdk__outline_free(&o);
    }
    cid_ink();

    free(data);
    if (!fails)
        printf("cff_regression: OK\n");
    return fails ? 1 : 0;
}

/*
 * ebdt_regression — embedded bitmap strikes (EBLC/EBDT/EBSC) on a
 * generated fixture (tests/gen_bitmap_font.py, whose docstring defines
 * the pixels): which strike a size selects (exact for a font with
 * outlines, the nearest for a bitmap-only font), the bitmap advance in
 * place of the outline's, the switch that draws outlines at every size,
 * the scaled strikes of EBSC, the empty bitmap, a record cut short, and
 * the outlines a variable font draws away from its default coordinates.
 * The pixels themselves are compared with FreeType's by
 * tests/ebdt_reference.py.
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_EBDT_FIXTURE
#define FDK_EBDT_FIXTURE "build/ebdt.ttf"
#endif
#ifndef FDK_EBDT_ONLY_FIXTURE
#define FDK_EBDT_ONLY_FIXTURE "build/ebdt_only.ttf"
#endif

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("ebdt_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

enum { W = 128, H = 128, PEN = 30, BASE = 80 };

/* the fixture's glyph numbers that share metrics */
static const int pair[] = { 0, 1, 2, 3, 4, 4, 6, 7, 8, 8, 10, 11, 12, 13, 14 };

static void metrics(int n, int *w, int *h, int *bx, int *by, int *adv)
{
    int k = pair[n];
    *w = 5 + k % 4;
    *h = 6 + k % 3;
    *bx = k % 3;
    *by = *h - 1 - k % 2;
    *adv = *w + 2;
}

/* the pixel value of glyph n's bitmap at strike 16, 1 bit per pixel */
static int ink(int n, int x, int y)
{
    return (3 * x + 5 * y + n) % 7 < 3;
}

static int coverage(const fdk_canvas *cv, int x, int y)
{
    fdk_color c = fdk_canvas_pixels((fdk_canvas *)cv)[y * W + x];
    return 255 - (int)fdk_color_r(c);
}

/* the ink mass of the canvas: the sum of the coverages (a scaled bitmap
 * keeps its mass whatever its pixels) */
static long ink_mass(const fdk_canvas *cv)
{
    long mass = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            mass += coverage(cv, x, y);
    return mass;
}

/* the ink of the canvas: its count and its extents in pixels from the pen
 * position and the baseline */
static int ink_box(const fdk_canvas *cv, int *x0, int *y0, int *x1, int *y1)
{
    int count = 0;
    *x0 = W, *y0 = H, *x1 = -1, *y1 = -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (coverage(cv, x, y) > 8) {
                count++;
                if (x < *x0) *x0 = x;
                if (x > *x1) *x1 = x;
                if (y < *y0) *y0 = y;
                if (y > *y1) *y1 = y;
            }
    *x0 -= PEN, *x1 -= PEN, *y0 -= BASE, *y1 -= BASE;
    return count;
}

static void draw(fdk_canvas *cv, fdk_font *f, int n)
{
    unsigned cp = 0xE000u + (unsigned)n;
    char text[8];
    text[0] = (char)(0xE0 | (cp >> 12));
    text[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    text[2] = (char)(0x80 | (cp & 0x3F));
    text[3] = 0;
    fdk_canvas_clear(cv, 0xFFFFFFFF);
    fdk_canvas_draw_text(cv, f, PEN, BASE, text, -1, 0xFF000000);
}

/* every pixel of glyph n's bitmap at strike 16 is where the fixture says,
 * in the text colour at full coverage, and nothing else is drawn */
static void check_bitmap(fdk_canvas *cv, fdk_font *f, int n, const char *what)
{
    int w, h, bx, by, adv;
    metrics(n, &w, &h, &bx, &by, &adv);
    draw(cv, f, n);
    bool ok = true;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            ok &= (coverage(cv, PEN + bx + x, BASE - by + y) > 250) == (ink(n, x, y) != 0);
    CHECK(ok, "%s: the %dx%d bitmap's pixels", what, w, h);
    int x0, y0, x1, y1;
    int count = ink_box(cv, &x0, &y0, &x1, &y1);
    int expect = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            expect += ink(n, x, y) != 0;
    CHECK(count == expect, "%s: %d ink pixels (the bitmap alone)", what, count);
}

int main(void)
{
    fdk_canvas *cv = fdk_canvas_create(W, H);
    CHECK(cv != NULL, "a canvas");
    if (!cv)
        return 1;

    /* ---- the font with outlines */
    fdk_font *f = fdk_font_load_px(FDK_EBDT_FIXTURE, 0, 16);
    if (!f) {
        printf("ebdt_regression: cannot load " FDK_EBDT_FIXTURE ": %s\n", fdk_last_error());
        return 1;
    }
    CHECK(fdk_font_embedded_bitmaps(f), "embedded bitmaps are on by default");
    /* at the strike's size the bitmap draws: the plain formats, the
     * composites and the empty glyph */
    check_bitmap(cv, f, 0, "index 1 image 1");
    check_bitmap(cv, f, 2, "index 3 image 2");
    check_bitmap(cv, f, 4, "index 2 image 5");
    check_bitmap(cv, f, 6, "index 4 image 6");
    check_bitmap(cv, f, 8, "index 5 image 7");
    /* composites: the union of the components at their offsets */
    {
        int x0, y0, x1, y1, count;
        /* gid 16: glyph 6 at (0, 0) and glyph 8 at (3, 2) */
        draw(cv, f, 10);
        count = ink_box(cv, &x0, &y0, &x1, &y1);
        int expect = 0;
        for (int y = 0; y < 20; y++)
            for (int x = 0; x < 20; x++) {
                int v = 0;
                if (x < 5 && y < 6) v |= ink(0, x, y);
                if (x >= 3 && y >= 2 && x - 3 < 7 && y - 2 < 8) v |= ink(2, x - 3, y - 2);
                expect += v != 0;
            }
        CHECK(count == expect, "composite 16: %d ink pixels (the union), %d expected", count, expect);
        /* gid 17: glyph 7 at (1, 1) over glyph 6 at (2, 3), overlapping */
        draw(cv, f, 11);
        count = ink_box(cv, &x0, &y0, &x1, &y1);
        expect = 0;
        for (int y = 0; y < 20; y++)
            for (int x = 0; x < 20; x++) {
                int v = 0;
                if (x >= 1 && y >= 1 && x - 1 < 6 && y - 1 < 7) v |= ink(1, x - 1, y - 1);
                if (x >= 2 && y >= 3 && x - 2 < 5 && y - 3 < 6) v |= ink(0, x - 2, y - 3);
                expect += v != 0;
            }
        CHECK(count == expect, "composite 17: %d ink pixels", count);
        /* gid 19: an empty bitmap: nothing, and its advance */
        draw(cv, f, 13);
        count = ink_box(cv, &x0, &y0, &x1, &y1);
        CHECK(count == 0, "the empty bitmap draws nothing (%d pixels)", count);
        unsigned cp = 0xE000u + 13u;
        char text[8];
        text[0] = (char)(0xE0 | (cp >> 12));
        text[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        text[2] = (char)(0x80 | (cp & 0x3F));
        text[3] = 0;
        CHECK(fdk_text_width_266(f, text, -1) == 4 * 64, "the empty bitmap's advance is 4 px");
        /* gid 20: the cut record: the outline draws, with the outline's
         * advance (60 units of 100 at 16 px) */
        draw(cv, f, 14);
        count = ink_box(cv, &x0, &y0, &x1, &y1);
        CHECK(count > 30, "the cut record draws the outline (%d pixels)", count);
        text[2] = (char)(0x80 | ((0xE000u + 14u) & 0x3F));
        CHECK(abs(fdk_text_width_266(f, text, -1) - 614) <= 1, "the cut record keeps the outline's advance");
    }
    /* the bitmap advance replaces the outline's at the strike's size */
    {
        char text[8] = { (char)0xEE, (char)0x80, (char)0x80, 0 }; /* gid 6 */
        int w, h, bx, by, adv;
        metrics(0, &w, &h, &bx, &by, &adv);
        CHECK(fdk_text_width_266(f, text, -1) == adv * 64, "the bitmap advance at the strike's size (%d px)", adv);
        /* another size: the outline, its advance, no bitmap */
        fdk_font_set_size_px(f, 15);
        int x0, y0, x1, y1;
        draw(cv, f, 0);
        int count = ink_box(cv, &x0, &y0, &x1, &y1);
        CHECK(count > 30, "at 15 px the outline draws (%d pixels)", count);
        CHECK(abs(fdk_text_width_266(f, text, -1) - 576) <= 1, "at 15 px the outline's advance");
        /* the switch: outlines at the strike's size */
        fdk_font_set_size_px(f, 16);
        fdk_font_set_embedded_bitmaps(f, false);
        CHECK(!fdk_font_embedded_bitmaps(f), "embedded bitmaps off");
        draw(cv, f, 0);
        count = ink_box(cv, &x0, &y0, &x1, &y1);
        CHECK(count > 30, "with the bitmaps off the outline draws at 16 px (%d pixels)", count);
        CHECK(abs(fdk_text_width_266(f, text, -1) - 614) <= 1, "with the bitmaps off the outline's advance");
        fdk_font_set_embedded_bitmaps(f, true);
        draw(cv, f, 0);
        int expect = 0;
        for (int y = 0; y < 6; y++)
            for (int x = 0; x < 5; x++)
                expect += ink(0, x, y) != 0;
        count = ink_box(cv, &x0, &y0, &x1, &y1);
        CHECK(count == expect, "back on: the bitmap draws again (%d pixels)", count);
    }
    /* the other depths draw their bitmaps at their sizes */
    {
        int x0, y0, x1, y1;
        fdk_font_set_size_px(f, 24);
        draw(cv, f, 0);
        int count = ink_box(cv, &x0, &y0, &x1, &y1);
        CHECK(count > 20, "the 8-bit strike at 24 px draws (%d pixels)", count);
        fdk_font_set_size_px(f, 32);
        draw(cv, f, 1);
        count = ink_box(cv, &x0, &y0, &x1, &y1);
        CHECK(count > 20, "the 4-bit strike at 32 px draws (%d pixels)", count);
        fdk_font_set_size_px(f, 40);
        draw(cv, f, 2);
        count = ink_box(cv, &x0, &y0, &x1, &y1);
        CHECK(count > 20, "the 2-bit strike at 40 px draws (%d pixels)", count);
    }
    /* EBSC: strike 16 scaled to 48 (every pixel a 3 x 3 block) and to 8 */
    {
        int x0, y0, x1, y1, sx0, sy0, sx1, sy1;
        fdk_font_set_size_px(f, 16);
        draw(cv, f, 0);
        int small = ink_box(cv, &sx0, &sy0, &sx1, &sy1);
        long small_mass = ink_mass(cv);
        fdk_font_set_size_px(f, 48);
        draw(cv, f, 0);
        int big = ink_box(cv, &x0, &y0, &x1, &y1);
        long big_mass = ink_mass(cv);
        CHECK(big_mass >= small_mass * 9 * 9 / 10 && big_mass <= small_mass * 9 * 11 / 10,
              "the strike scaled to 48 px has nine times the ink mass (%ld for %ld)", big_mass, small_mass);
        /* every pixel becomes a 3 x 3 block: the box runs from three times
         * its first pixel to three times its last pixel plus two */
        CHECK(abs(x0 - 3 * sx0) <= 1 && abs(x1 - (3 * sx1 + 2)) <= 1 && abs(y0 - 3 * sy0) <= 1 &&
                  abs(y1 - (3 * sy1 + 2)) <= 1,
              "the scaled bitmap's box is three times the bitmap's (%d,%d-%d,%d for %d,%d-%d,%d)",
              x0, y0, x1, y1, sx0, sy0, sx1, sy1);
        CHECK(big > small, "the scaled bitmap covers more pixels (%d for %d)", big, small);
        fdk_font_set_size_px(f, 8);
        draw(cv, f, 0);
        long half_mass = ink_mass(cv);
        CHECK(half_mass > 0 && half_mass <= small_mass, "the strike scaled to 8 px draws less ink (%ld for %ld)",
              half_mass, small_mass);
    }
    /* a variable font away from its default coordinates draws its outlines */
    {
        fdk_font_set_size_px(f, 16);
        fdk_variation_axis axes[4];
        int n = fdk_font_variation_axes(f, axes, 4);
        CHECK(n == 1, "the fixture has one axis (%d)", n);
        if (n == 1) {
            CHECK(fdk_font_set_variation(f, axes[0].tag, 700.0), "the axis is set");
            int x0, y0, x1, y1;
            draw(cv, f, 0);
            int count = ink_box(cv, &x0, &y0, &x1, &y1);
            CHECK(count > 30, "at wght 700 the outline draws (%d pixels)", count);
            CHECK(fdk_font_set_variation(f, axes[0].tag, 400.0), "the axis is reset");
            draw(cv, f, 0);
            int expect = 0;
            for (int y = 0; y < 6; y++)
                for (int x = 0; x < 5; x++)
                    expect += ink(0, x, y) != 0;
            count = ink_box(cv, &x0, &y0, &x1, &y1);
            CHECK(count == expect, "back at the default the bitmap draws (%d pixels)", count);
        }
    }
    fdk_font_destroy(f);

    /* ---- the bitmap-only font: the nearest strike, scaled between them */
    f = fdk_font_load_px(FDK_EBDT_ONLY_FIXTURE, 0, 16);
    if (!f) {
        printf("ebdt_regression: cannot load " FDK_EBDT_ONLY_FIXTURE ": %s\n", fdk_last_error());
        return 1;
    }
    {
        int x0, y0, x1, y1, a0, b0, a1, b1;
        char text[4] = "A";
        fdk_canvas_clear(cv, 0xFFFFFFFF);
        fdk_canvas_draw_text(cv, f, PEN, BASE, text, -1, 0xFF000000);
        int s16 = ink_box(cv, &x0, &y0, &x1, &y1);
        int expect = 0;
        for (int y = 0; y < 6; y++)
            for (int x = 0; x < 5; x++)
                expect += ink(0, x, y) != 0;
        CHECK(s16 == expect, "the bitmap-only font at 16 px draws its strike (%d pixels)", s16);
        CHECK(fdk_text_width_266(f, text, -1) == 7 * 64, "its advance is the bitmap's");
        fdk_font_set_size_px(f, 32);
        fdk_canvas_clear(cv, 0xFFFFFFFF);
        fdk_canvas_draw_text(cv, f, PEN, BASE, text, -1, 0xFF000000);
        int s32 = ink_box(cv, &a0, &b0, &a1, &b1);
        CHECK(s32 == 4 * expect, "at 32 px the doubled strike (%d pixels for %d)", s32, expect);
        CHECK(fdk_text_width_266(f, text, -1) == 14 * 64, "at 32 px the doubled advance");
        fdk_font_set_size_px(f, 24);
        fdk_canvas_clear(cv, 0xFFFFFFFF);
        fdk_canvas_draw_text(cv, f, PEN, BASE, text, -1, 0xFF000000);
        int mid = ink_box(cv, &x0, &y0, &x1, &y1);
        /* between the strikes: the nearer (32, the larger on a tie) scaled
         * to 3/4 */
        CHECK(mid > s32 / 3 && mid < s32, "at 24 px the 32 strike scaled down (%d pixels for %d)", mid, s32);
        CHECK(abs(x0 - (a0 * 3) / 4) <= 2 && abs(y0 - (b0 * 3) / 4) <= 2,
              "the scaled bitmap starts at 3/4 of the strike's (%d,%d for %d,%d)", x0, y0, a0, b0);
        /* off: a bitmap-only font draws nothing */
        fdk_font_set_embedded_bitmaps(f, false);
        fdk_canvas_clear(cv, 0xFFFFFFFF);
        fdk_canvas_draw_text(cv, f, PEN, BASE, text, -1, 0xFF000000);
        mid = ink_box(cv, &x0, &y0, &x1, &y1);
        CHECK(mid == 0, "with the bitmaps off a bitmap-only font draws nothing (%d)", mid);
    }
    fdk_font_destroy(f);
    fdk_canvas_destroy(cv);
    printf("ebdt_regression: %s\n", fails ? "FAILED" : "all checks passed");
    return fails ? 1 : 0;
}

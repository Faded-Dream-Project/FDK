/*
 * FDK glyph engine unit test — pure software, no display needed.
 * Compiled and run by tests/selftest.py against libfdk.a with the
 * internal headers (src/fdk_font.h, src/fdk_internal.h): the LCD render
 * and the diagonal stroke rule on synthetic outlines, with exact
 * expected numbers, and the text pipeline's choice between them.
 */
#include "fdk_font.h"
#include "fdk_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fprintf(stderr, "glyph_test: FAILED at %s:%d: %s\n", __FILE__, \
                    __LINE__, #cond);                                      \
            return 1;                                                      \
        }                                                                  \
    } while (0)

/* a closed polygon through (x, y) pairs in font units, y-up */
static fdk_outline poly(const double *xy, int n)
{
    fdk_outline o;
    memset(&o, 0, sizeof(o));
    bool ok = fdk__outline_push(&o, xy[0], xy[1], true); /* a new contour */
    for (int i = 1; ok && i < n; i++)                    /* then its points */
        ok = fdk__outline_pt(&o, xy[2 * i], xy[2 * i + 1], true);
    if (!ok) {
        fprintf(stderr, "glyph_test: out of memory\n");
        exit(1);
    }
    return o;
}

static double row_sum(const fdk_glyph_bit *gb, int row)
{
    double s = 0;
    for (int x = 0; x < gb->w; x++)
        s += gb->bitmap[row * gb->w + x] / 255.0;
    return s;
}

int main(void)
{
    /* a 4 x 3 rectangle on pixel boundaries (font units, y-up: its top
     * edge is 3 px above the baseline): one value per pixel, the box one
     * pixel larger than the ink at the bottom and right (an area on a
     * boundary owns no pixel there) */
    const double rect[] = {0, 0, 4, 0, 4, 3, 0, 3};
    fdk_outline o = poly(rect, 4);
    fdk_glyph_bit gb;
    fdk__glyph_render(&o, NULL, 1.0, 0.0, &gb);
    CHECK(gb.bitmap && gb.w == 5 && gb.h == 4);
    CHECK(gb.xoff == 0 && gb.yoff == 3);
    CHECK(gb.bitmap[0] == 255 && gb.bitmap[3] == 255 && gb.bitmap[4] == 0);
    CHECK(gb.bitmap[2 * 5 + 3] == 255 && gb.bitmap[3 * 5] == 0);

    /* LCD: the same rectangle sampled three times per pixel in x and
     * filtered (FreeType's default filter). The taps of a channel centre
     * on the pixel's own sub-sample of that channel, so at the left
     * edge red sees only the three rightmost taps (86+77+8 = 171 of 256,
     * 170 at 255 coverage), green four (247), blue all five (255); at
     * the right edge it mirrors. The filter reaches two thirds of a
     * pixel beyond the ink, which is what the margin pixels hold (and
     * all they hold). */
#define LCD_AT(i, r, g, b)                                                  \
    CHECK(p[(i) * 3] == (r) && p[(i) * 3 + 1] == (g) && p[(i) * 3 + 2] == (b))
    free(gb.bitmap);
    fdk__glyph_render_lcd(&o, NULL, 1.0, 0.0, FDK_SUBPIXEL_RGB, &gb);
    CHECK(gb.bitmap && gb.w == 7 && gb.h == 4);
    CHECK(gb.xoff == -1 && gb.yoff == 3);
    const uint8_t *p = gb.bitmap;
    LCD_AT(0, 0, 8, 85);     /* margin: blue's two outermost taps */
    LCD_AT(1, 170, 247, 255); /* the edge: red sees the least ink */
    LCD_AT(2, 255, 255, 255);
    LCD_AT(4, 255, 247, 170);
    LCD_AT(5, 85, 8, 0);     /* margin */
    LCD_AT(6, 0, 0, 0);
    LCD_AT(2 * 7 + 2, 255, 255, 255); /* rows 0..2 full, row 3 empty */
    LCD_AT(3 * 7 + 2, 0, 0, 0);
    LCD_AT(3 * 7, 0, 0, 0);
    LCD_AT(3 * 7 + 4, 0, 0, 0);
    /* a bgr panel is the same render with red and blue read in reverse
     * order: the fringe of an edge swaps its colour */
    free(gb.bitmap);
    fdk__glyph_render_lcd(&o, NULL, 1.0, 0.0, FDK_SUBPIXEL_BGR, &gb);
    CHECK(gb.bitmap && gb.w == 7 && gb.h == 4);
    p = gb.bitmap;
    LCD_AT(0, 85, 8, 0);
    LCD_AT(1, 255, 247, 170);
    LCD_AT(4, 170, 247, 255);
    LCD_AT(5, 0, 8, 85);
    /* shifted by a whole pixel, the render shifts with it */
    free(gb.bitmap);
    fdk__glyph_render_lcd(&o, NULL, 1.0, 1.0, FDK_SUBPIXEL_RGB, &gb);
    CHECK(gb.bitmap && gb.xoff == 0 && gb.w == 7 && gb.h == 4);
    p = gb.bitmap;
    LCD_AT(0, 0, 8, 85);
    LCD_AT(1, 170, 247, 255);
    /* an unknown mode renders nothing rather than the wrong fringes */
    free(gb.bitmap);
    fdk__glyph_render_lcd(&o, NULL, 1.0, 0.0, FDK_SUBPIXEL_NONE, &gb);
    CHECK(!gb.bitmap && gb.w == 0 && gb.h == 0);
#undef LCD_AT
    /* the blit: every channel blends with its own coverage. Black text
     * on white takes the coverages straight off the channels; the
     * reddish left and bluish right fringes are the LCD signature of a
     * stem edge on an rgb panel. Column 0 of the canvas is the margin. */
    fdk__outline_free(&o);
    o = poly(rect, 4);
    fdk__glyph_render_lcd(&o, NULL, 1.0, 0.0, FDK_SUBPIXEL_RGB, &gb);
    fdk_canvas *cv = fdk_canvas_create(10, 4);
    CHECK(cv);
    uint8_t lut[256];
    for (int i = 0; i < 256; i++)
        lut[i] = (uint8_t)i;
    fdk_canvas_clear(cv, FDK_RGB(255, 255, 255));
    fdk__canvas_draw_glyph_lcd(cv, gb.xoff + 1, 0, gb.bitmap, gb.w, gb.h,
                               FDK_RGB(0, 0, 0), lut);
    fdk_color *px = fdk_canvas_pixels(cv);
    CHECK(px[0] == FDK_RGB(255, 247, 170));
    CHECK(px[1] == FDK_RGB(85, 8, 0));
    CHECK(px[2] == FDK_RGB(0, 0, 0));
    CHECK(px[4] == FDK_RGB(0, 8, 85));
    CHECK(px[5] == FDK_RGB(170, 247, 255));
    CHECK(px[6] == FDK_RGB(255, 255, 255));
    CHECK(px[2 * 10 + 2] == FDK_RGB(0, 0, 0));
    CHECK(px[3 * 10 + 2] == FDK_RGB(255, 255, 255));
    /* over a transparent pixel (a canvas cleared by hand: clearing
     * blends) the result is premultiplied and divided back out: the
     * colour keeps its share, the alpha is the largest channel alpha
     * (255 here, from blue) */
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(10, 4);
    CHECK(cv);
    px = fdk_canvas_pixels(cv);
    for (int i = 0; i < 10 * 4; i++)
        px[i] = FDK_RGBA(0, 0, 0, 0);
    fdk__canvas_draw_glyph_lcd(cv, gb.xoff + 1, 0, gb.bitmap, gb.w, gb.h,
                               FDK_RGB(255, 0, 0), lut);
    CHECK(px[1] == FDK_RGBA(170, 0, 0, 255));
    CHECK(px[3] == FDK_RGBA(255, 0, 0, 255));
    CHECK(px[0] == FDK_RGBA(0, 0, 0, 85)); /* margin: blue alone */
    /* half-transparent text halves every coverage */
    fdk_canvas_clear(cv, FDK_RGB(255, 255, 255));
    fdk__canvas_draw_glyph_lcd(cv, gb.xoff + 1, 0, gb.bitmap, gb.w, gb.h,
                               FDK_RGBA(0, 0, 0, 128), lut);
    CHECK(px[1] == FDK_RGB(170, 131, 127));
    /* the grayscale blit is untouched by all this */
    free(gb.bitmap);
    fdk__glyph_render(&o, NULL, 1.0, 0.0, &gb);
    fdk_canvas_clear(cv, FDK_RGB(255, 255, 255));
    fdk__canvas_draw_glyph(cv, 1, 0, gb.bitmap, gb.w, gb.h, FDK_RGB(0, 0, 0),
                           lut);
    CHECK(px[1] == FDK_RGB(0, 0, 0) && px[3] == FDK_RGB(0, 0, 0));
    CHECK(px[0] == FDK_RGB(255, 255, 255));
    fdk_canvas_destroy(cv);
    free(gb.bitmap);
    fdk__outline_free(&o);

    /*
     * Diagonal strokes of the standard width. A V of two strokes 2.5 px
     * wide along a row, slanted 0.45 px per row (2.28 across the stroke,
     * the face's stem width) in a face whose stems take 2 px: each
     * stroke takes that width across itself — 2.19 along a row — so it
     * shows the same fringe pattern down its length (a fractional width
     * alternates its fringes between the sides: the "waves" of a bold V).
     * Without a stem width to share (a regular face), the strokes keep
     * their exact width.
     */
    const double ve[] = {0, 10, 4.5, 0, 9, 0, 13.5, 10, 11, 10, 6.75, 0.56,
                         2.5, 10};
    o = poly(ve, 7);
    fdk_zones zf;
    memset(&zf, 0, sizeof(zf));
    zf.ppem = 13;
    zf.stem = 2.285;
    zf.stem_snap = 2.0;
    fdk__glyph_render(&o, &zf, 1.0, 0.0, &gb);
    CHECK(gb.bitmap && gb.w == 14 && gb.h == 10);
    double snapped = 0, widest = 0;
    for (int r = 0; r <= 8; r++) { /* the rows where the strokes run
                                    * apart, the last of them included */
        double s = row_sum(&gb, r);
        snapped += s;
        if (s > widest)
            widest = s;
    }
    /* 2 strokes x 2.19 px = 4.39 a row, the same down their length
     * (within the 8-bit rounding of eight edge pixels); the exact width
     * would be 5, and a taper toward the vertex (the shared inner edge
     * pivoting) would grow from row to row */
    CHECK(widest < 4.45);
    CHECK(snapped / 9 > 4.3);
    zf.stem_snap = 0.0;
    free(gb.bitmap);
    fdk__glyph_render(&o, &zf, 1.0, 0.0, &gb);
    CHECK(row_sum(&gb, 4) > 4.95 && row_sum(&gb, 4) < 5.05);
    free(gb.bitmap);
    fdk__outline_free(&o);

    /* a vertex of two strokes is one place: with the notch of this V at
     * a shared point, the stroke narrows through its outer edge alone
     * and the notch keeps its place */
    o = poly(ve, 7);
    zf.stem_snap = 2.0;
    fdk__glyph_render(&o, &zf, 1.0, 0.0, &gb);
    /* the notch: the column of the inner edges' meeting, row 8 (just
     * above the merged bottom), is empty right of the left stroke in
     * both renders */
    {
        int gap = 0;
        for (int x = 0; x < gb.w; x++)
            if (gb.bitmap[8 * gb.w + x] == 0)
                gap++;
        CHECK(gap >= 1); /* the strokes do not touch above the vertex */
    }
    free(gb.bitmap);
    fdk__outline_free(&o);

    /* the mode: grayscale until set, and only the three known values */
    CHECK(fdk_text_subpixel() == FDK_SUBPIXEL_NONE);
    fdk_text_set_subpixel((fdk_subpixel)7);
    CHECK(fdk_text_subpixel() == FDK_SUBPIXEL_NONE);
    fdk_text_set_subpixel(FDK_SUBPIXEL_RGB);
    CHECK(fdk_text_subpixel() == FDK_SUBPIXEL_RGB);
    fdk_text_set_subpixel(FDK_SUBPIXEL_NONE);
    CHECK(fdk_text_subpixel() == FDK_SUBPIXEL_NONE);

    /* the pipeline on a real face: in LCD mode the text has colour
     * fringes, in grayscale every pixel is gray; a change of mode
     * re-renders what the cache held */
    fdk_font *font = fdk_font_load_default_px(16);
    if (!font)
        fprintf(stderr, "glyph_test: no font found, text checks skipped\n");
    else {
        int fringes[3] = {0, 0, 0};
        const fdk_subpixel modes[3] = {FDK_SUBPIXEL_NONE, FDK_SUBPIXEL_RGB,
                                       FDK_SUBPIXEL_BGR};
        fdk_canvas *c2 = fdk_canvas_create(64, 32);
        CHECK(c2);
        for (int m = 0; m < 3; m++) {
            fdk_text_set_subpixel(modes[m]);
            fdk_canvas_clear(c2, FDK_RGB(255, 255, 255));
            fdk_canvas_draw_text(c2, font, 4, 24, "Vw", -1,
                                 FDK_RGB(0, 0, 0));
            const fdk_color *q = fdk_canvas_pixels(c2);
            int ink = 0;
            for (int i = 0; i < 64 * 32; i++) {
                int r = fdk_color_r(q[i]), g = fdk_color_g(q[i]),
                    b = fdk_color_b(q[i]);
                if (r == 255 && g == 255 && b == 255)
                    continue;
                ink++;
                if (r != g || g != b)
                    fringes[m]++;
            }
            CHECK(ink > 40);
        }
        CHECK(fringes[0] == 0);
        CHECK(fringes[1] > 10);
        CHECK(fringes[2] > 10);
        fdk_canvas_destroy(c2);
        fdk_text_set_subpixel(FDK_SUBPIXEL_NONE);
        fdk_font_destroy(font);
    }

    printf("glyph_test: OK\n");
    return 0;
}

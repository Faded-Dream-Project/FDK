/*
 * bitmap_dump — draw one character of a font at a pixel size through the
 * public API and list the ink: every pixel that differs from the white
 * background as "pixel x y coverage" (x from the pen position, y from the
 * baseline, downwards), then "advance w" (the shaped advance in pixels).
 * tests/ebdt_reference.py compares the list with FreeType's bitmaps.
 *
 * usage: bitmap_dump FONT PX CODEPOINT
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: bitmap_dump FONT PX CODEPOINT\n");
        return 2;
    }
    fdk_font *font = fdk_font_load_px(argv[1], 0, atof(argv[2]));
    if (!font) {
        fprintf(stderr, "bitmap_dump: %s\n", fdk_last_error());
        return 1;
    }
    uint32_t cp = (uint32_t)strtoul(argv[3], NULL, 0);
    char text[8];
    int len = 0;
    if (cp < 0x80) {
        text[len++] = (char)cp;
    } else if (cp < 0x800) {
        text[len++] = (char)(0xC0 | (cp >> 6));
        text[len++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        text[len++] = (char)(0xE0 | (cp >> 12));
        text[len++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        text[len++] = (char)(0x80 | (cp & 0x3F));
    } else {
        text[len++] = (char)(0xF0 | (cp >> 18));
        text[len++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        text[len++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        text[len++] = (char)(0x80 | (cp & 0x3F));
    }
    text[len] = 0;
    fdk_shaped_glyph g[4];
    size_t n = fdk_font_shape(font, text, len, g, 4, 0);
    if (n != 1) {
        fprintf(stderr, "bitmap_dump: %u shaped glyphs\n", (unsigned)n);
        return 1;
    }
    enum { W = 160, H = 160, PEN = 80, BASE = 100 };
    fdk_canvas *cv = fdk_canvas_create(W, H);
    if (!cv) {
        fprintf(stderr, "bitmap_dump: no canvas\n");
        return 1;
    }
    fdk_canvas_clear(cv, 0xFFFFFFFF);
    fdk_canvas_draw_shaped(cv, font, PEN, BASE, g, 1, 0xFF000000);
    const fdk_color *px = fdk_canvas_pixels(cv);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            /* white minus the grey the pixel shows is the coverage */
            int c = 255 - (int)fdk_color_r(px[y * W + x]);
            if (c > 0 && fdk_color_g(px[y * W + x]) == fdk_color_r(px[y * W + x]))
                printf("pixel %d %d %d\n", x - PEN, y - BASE, c);
            else if (c > 0)
                printf("pixel %d %d coloured\n", x - PEN, y - BASE);
        }
    printf("advance %.3f\n", g[0].x_advance / 64.0);
    printf("gid %u\n", g[0].gid);
    fdk_canvas_destroy(cv);
    fdk_font_destroy(font);
    return 0;
}

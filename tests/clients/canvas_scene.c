/*
 * canvas_scene — a fixed scene drawn on an 800x600 canvas, its pixels
 * written as raw RGB (three bytes a pixel, rows top to bottom): the FDK
 * side of the comparison with Qt's canvas painter
 * (tests/qt_canvas.py draws the same scene with QPainter; the self test
 * compares the two pixel by pixel where they must agree).
 *
 * The scene (white background):
 *   1  an opaque red box (20,20 100x50)
 *   2  a half-transparent blue box over white (140,20 100x50)
 *   3  a black one-pixel line from (20,100) to (300,100)
 *   4  a black diagonal stroke of width 1 from (20,120) to (300,200)
 *   5  a star of 2,000 points around (400,300), radii 150 and 75, green
 *   6  "Hello, Canvas!" in DejaVu Sans 32 px, its baseline at (20,580)
 *   7  a linear gradient from red to blue across the box (20,450 200x50)
 *   8  a black box seen through a circular clip of radius 60 at (600,100)
 * usage: canvas_scene OUT.rgb [FONT]
 */
#include <fdk/fdk.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: canvas_scene OUT.rgb [FONT]\n");
        return 2;
    }
    const char *font_path = argc > 2 ? argv[2] : "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    fdk_canvas *cv = fdk_canvas_create(800, 600);
    if (!cv) {
        fprintf(stderr, "canvas_scene: %s\n", fdk_last_error());
        return 1;
    }
    fdk_canvas_clear(cv, 0xFFFFFFFFu);
    /* 1, 2 */
    fdk_canvas_fill_rect(cv, 20, 20, 100, 50, 0xFFFF0000u);
    fdk_canvas_fill_rect(cv, 140, 20, 100, 50, 0x800000FFu);
    /* 3 */
    fdk_canvas_draw_line(cv, 20, 100, 300, 100, 0xFF000000u);
    /* 4 */
    fdk_path *p = fdk_path_create();
    fdk_path_move_to(p, 20, 120);
    fdk_path_line_to(p, 300, 200);
    fdk_stroke_style st = { .width = 1.0, .join = FDK_JOIN_ROUND, .cap = FDK_CAP_ROUND,
                            .miter_limit = 4.0 };
    fdk_canvas_stroke_path(cv, p, &st, 0xFF000000u);
    fdk_path_destroy(p);
    /* 5 */
    p = fdk_path_create();
    for (int i = 0; i < 2000; i++) {
        double a = i * 2 * M_PI / 2000.0, r = (i & 1) ? 75.0 : 150.0;
        double x = 400 + r * cos(a), y = 300 + r * sin(a);
        if (i == 0)
            fdk_path_move_to(p, x, y);
        else
            fdk_path_line_to(p, x, y);
    }
    fdk_path_close(p);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xFF00C000u);
    fdk_path_destroy(p);
    /* 6 */
    fdk_font *font = fdk_font_load_px(font_path, 0, 32);
    if (font) {
        fdk_canvas_draw_text(cv, font, 20, 580, "Hello, Canvas!", -1, 0xFF000000u);
        fdk_font_destroy(font);
    }
    /* 7 */
    fdk_round_box box = { .x = 20, .y = 450, .w = 200, .h = 50, .radius = { 0, 0, 0, 0 } };
    fdk_gradient g = { .x0 = 20, .y0 = 450, .x1 = 220, .y1 = 450, .from = 0xFFFF0000u,
                       .to = 0xFF0000FFu, .radial = false };
    fdk_canvas_gradient(cv, box, g);
    /* 8 */
    fdk_round_box circle = { .x = 540, .y = 40, .w = 120, .h = 120,
                             .radius = { 60, 60, 60, 60 } };
    if (fdk_canvas_push_clip(cv, circle)) {
        fdk_canvas_fill_rect(cv, 500, 0, 200, 200, 0xFF000000u);
        fdk_canvas_pop_clip(cv);
    }
    const fdk_color *px = fdk_canvas_pixels(cv);
    FILE *out = fopen(argv[1], "wb");
    if (!out) {
        fprintf(stderr, "canvas_scene: cannot write %s\n", argv[1]);
        return 1;
    }
    for (int i = 0; i < 800 * 600; i++) {
        unsigned char rgb[3] = { fdk_color_r(px[i]), fdk_color_g(px[i]), fdk_color_b(px[i]) };
        fwrite(rgb, 1, 3, out);
    }
    fclose(out);
    fdk_canvas_destroy(cv);
    return 0;
}

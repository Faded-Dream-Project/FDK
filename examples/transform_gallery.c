/*
 * transform_gallery — canvas affine transforms on one canvas.
 *
 * Left: a ring of twelve small squares, each drawn with the same
 * save / rotate / draw / restore sequence, around a dashed circle.
 *
 * Middle: a rounded box squeezed by a nonuniform scale and slanted by
 * a shear, filled with a linear gradient whose axis turns with it; a
 * drop shadow follows the same transform.
 *
 * Right: a picture rotated by a third of a turn, text running down the
 * side under a quarter turn and a scaled headline, and a rounded clip
 * turned by 45 degrees masking a group.
 *
 * Every shape uses the ordinary canvas primitives; only the transform
 * changes between them. fdk_canvas_reset_matrix returns to pixels.
 */
#include "args.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define BG      FDK_RGB(0x10, 0x12, 0x18)
#define INK_A   FDK_RGB(0x53, 0xE0, 0xD3)
#define INK_B   FDK_RGB(0xE0, 0xA5, 0x3F)
#define INK_C   FDK_RGB(0x9D, 0x4F, 0xEA)
#define INK_D   FDK_RGB(0xE0, 0x6C, 0x6C)
#define INK_E   FDK_RGB(0x8A, 0xB4, 0xF8)

/* a checkerboard picture built in memory: four coloured quadrants */
static void picture(uint32_t *pixels, int n)
{
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            int q = (x >= n / 2) + 2 * (y >= n / 2);
            unsigned r = q == 0 || q == 3 ? 0xe0 : 0x40;
            unsigned g = q == 1 ? 0xe0 : 0x40;
            unsigned b = q == 2 ? 0xe0 : 0x40;
            pixels[(size_t)y * n + x] = FDK_RGB(r, g, b);
        }
}

/* every coordinate below is content-relative; `ox, oy` is the client
 * origin inside the CSD window canvas (fdk_window_content_rect) */
static void draw(fdk_canvas *cv, int ox, int oy, fdk_font *font)
{
    fdk_canvas_clear(cv, BG);
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, ox, oy);

    /* ---- left: a ring of squares around a dashed circle ---- */
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, 110, 150);
    fdk_canvas_stroke_line(cv, -78, 0, 78, 0, 1, INK_E);
    fdk_canvas_stroke_line(cv, 0, -78, 0, 78, 1, INK_E);
    for (int i = 0; i < 12; i++) {
        fdk_canvas_save(cv);
        fdk_canvas_rotate(cv, i * M_PI / 6);
        fdk_canvas_translate(cv, 78, 0);
        fdk_canvas_fill_rect(cv, -7, -7, 14, 14, i % 3 ? INK_A : INK_B);
        fdk_canvas_restore(cv);
    }
    fdk_canvas_fill_rect(cv, -6, -6, 12, 12, INK_C);
    fdk_canvas_restore(cv);

    fdk_path *ring = fdk_path_create();
    for (int k = 0; k <= 48; k++) {
        double a = (double)k / 48 * 2 * M_PI;
        double x = 110 + 50 * cos(a), y = 150 + 50 * sin(a);
        if (k == 0)
            fdk_path_move_to(ring, x, y);
        else
            fdk_path_line_to(ring, x, y);
    }
    fdk_stroke_style dashed = FDK_STROKE_STYLE_INIT;
    dashed.width = 4;
    dashed.cap = FDK_CAP_ROUND;
    double pattern[2] = { 10, 6 };
    dashed.dash = pattern;
    dashed.dash_count = 2;
    fdk_canvas_stroke_path(cv, ring, &dashed, INK_D);
    fdk_path_destroy(ring);

    /* ---- middle: squeeze, shear and a gradient that follows ---- */
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, 320, 60);
    fdk_canvas_rotate(cv, -0.15);
    fdk_canvas_transform(cv, (fdk_matrix){ 1, 0, 0.35, 1, 0, 0 });
    fdk_canvas_scale(cv, 1.4, 0.8);
    fdk_round_box box = { 0, 0, 140, 70, { 18, 18, 18, 18 } };
    fdk_canvas_shadow(cv, box, 6, 8, 6, false, 0x90000000);
    fdk_canvas_gradient(cv, box, (fdk_gradient){ 0, 0, 140, 70, INK_C, INK_A, false });
    fdk_canvas_draw_round_rect(cv, 0, 0, 140, 70, 18, 3, INK_B);
    /* a stroke keeps its width in user units, so it is squeezed too */
    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 6;
    s.join = FDK_JOIN_ROUND;
    fdk_path *zig = fdk_path_create();
    fdk_path_move_to(zig, 14, 58);
    fdk_path_line_to(zig, 40, 14);
    fdk_path_line_to(zig, 66, 58);
    fdk_path_line_to(zig, 92, 14);
    fdk_path_line_to(zig, 118, 58);
    fdk_canvas_stroke_path(cv, zig, &s, INK_E);
    fdk_path_destroy(zig);
    fdk_canvas_restore(cv);

    /* the same box at identity for comparison */
    fdk_round_box plain = { 240, 170, 140, 70, { 18, 18, 18, 18 } };
    fdk_canvas_gradient(cv, plain, (fdk_gradient){ 240, 170, 380, 240, INK_C, INK_A, false });
    fdk_canvas_draw_round_rect(cv, 240, 170, 140, 70, 18, 3, INK_B);

    /* ---- right: a turned picture, turned text and a turned clip ---- */
    enum { N = 48 };
    uint32_t pixels[N * N];
    picture(pixels, N);
    fdk_image img = { N, N, pixels };
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, 500, 110);
    fdk_canvas_rotate(cv, M_PI / 5);
    fdk_canvas_draw_image_at(cv, &img, -45, -45, 90, 90);
    fdk_canvas_restore(cv);

    if (font) {
        fdk_canvas_save(cv);
        fdk_canvas_translate(cv, 610, 30);
        fdk_canvas_rotate(cv, M_PI / 2);
        fdk_canvas_draw_text(cv, font, 0, 0, "Turned text", -1, INK_E);
        fdk_canvas_restore(cv);
        fdk_canvas_save(cv);
        fdk_canvas_translate(cv, 410, 252);
        fdk_canvas_scale(cv, 2.0, 1.0);
        fdk_canvas_draw_text(cv, font, 0, 0, "Scaled", -1, INK_B);
        fdk_canvas_restore(cv);
    }

    /* a 45 degree rounded clip masking a group of stripes */
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, 560, 212);
    fdk_canvas_rotate(cv, M_PI / 4);
    fdk_canvas_push_clip(cv, (fdk_round_box){ -38, -38, 76, 76, { 20, 20, 20, 20 } });
    for (int i = -5; i <= 5; i++)
        fdk_canvas_fill_rect(cv, -60, i * 12 - 3, 120, 6, i % 2 ? INK_D : INK_A);
    fdk_canvas_pop_clip(cv);
    fdk_canvas_restore(cv);

    fdk_canvas_restore(cv);
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }

    fdk_font *font = fdk_font_load_default(14);
    fdk_window_desc desc = {
        .width = 640,
        .height = 260,
        .title = "FDK transform gallery",
        .app_id = "org.fadeddream.fdk.transforms",
        .resizable = false,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }

    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        int ox, oy;
        fdk_window_content_rect(win, &ox, &oy, NULL, NULL);
        draw(fdk_window_canvas(win), ox, oy, font);
        fdk_window_present(win);
        presented++;

        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;

        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
            ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }

    if (args.dump &&
        fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_font_destroy(font);
    fdk_shutdown();
    return 0;
}

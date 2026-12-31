/*
 * path_ops.c — the path operations and patterns on one window, public
 * headers only: a region with a hole, a path measured along its length
 * (dots every 30 units, each turned to face its direction), the
 * difference of two shapes filled with a three-stop gradient, a glyph
 * outline as a path under a pattern, a one-pixel cosmetic grid under a
 * scaled transform, a perspective view of a generated picture, and a
 * recorded drawing replayed beside its original.
 *
 *   --frames N     draw N frames and exit        --dump FILE.ppm
 */
#include <fdk/fdk.h>

#include "args.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 760
#define H 420

static fdk_path *square(double x, double y, double w, double h)
{
    fdk_path *p = fdk_path_create();
    fdk_path_move_to(p, x, y);
    fdk_path_line_to(p, x + w, y);
    fdk_path_line_to(p, x + w, y + h);
    fdk_path_line_to(p, x, y + h);
    fdk_path_close(p);
    return p;
}

static fdk_path *disc(double cx, double cy, double r)
{
    fdk_path *p = fdk_path_create();
    double k = 0.5522847498307936 * r;
    fdk_path_move_to(p, cx + r, cy);
    fdk_path_cubic_to(p, cx + r, cy + k, cx + k, cy + r, cx, cy + r);
    fdk_path_cubic_to(p, cx - k, cy + r, cx - r, cy + k, cx - r, cy);
    fdk_path_cubic_to(p, cx - r, cy - k, cx - k, cy - r, cx, cy - r);
    fdk_path_cubic_to(p, cx + k, cy - r, cx + r, cy - k, cx + r, cy);
    fdk_path_close(p);
    return p;
}

/* a 32x32 picture: a sky and a floor */
static void make_picture(fdk_image *img)
{
    img->w = img->h = 32;
    img->pixels = malloc(32 * 32 * sizeof *img->pixels);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++)
            img->pixels[y * 32 + x] = y < 16 ? FDK_RGB(0x70, 0xb0, 0xf0)
                                             : FDK_RGB(0x80 + (x % 8 < 4 ? 40 : 0), 0x60, 0x30);
}

static void draw(fdk_canvas *cv, fdk_font *label)
{
    fdk_canvas_clear(cv, FDK_RGB(0x1c, 0x1c, 0x24));
    int y = 20;

    /* a region: an L with a hole, painted rectangle by rectangle */
    fdk_region *r = fdk_region_create(10, y, 80, 100);
    fdk_region_union_rect(r, 90, y + 50, 60, 50);
    fdk_region_subtract_rect(r, 40, y + 30, 30, 30);
    int n = fdk_region_rect_count(r);
    for (int i = 0; i < n; i++) {
        int x, ry, w, h;
        fdk_region_rect(r, i, &x, &ry, &w, &h);
        fdk_canvas_fill_rect(cv, x, ry, w, h, FDK_RGB(0x40, 0x80, 0xff));
    }
    fdk_canvas_draw_text(cv, label, 10, y + 120, "region: an L with a hole", -1,
                         FDK_RGB(0xe0, 0xe0, 0xe0));
    fdk_region_destroy(r);

    /* measurement: a curve with a dot every 30 units, each drawn as a
     * short line along the curve's direction there */
    fdk_path *curve = fdk_path_create();
    fdk_path_move_to(curve, 180, y + 100);
    fdk_path_cubic_to(curve, 220, y - 40, 300, y + 160, 340, y + 20);
    fdk_stroke_style style = FDK_STROKE_STYLE_INIT;
    style.width = 1.5;
    fdk_canvas_stroke_path(cv, curve, &style, FDK_RGB(0xf0, 0xc0, 0x30));
    double len = fdk_path_length(curve);
    for (double d = 0; d <= len; d += 30) {
        double x, yy, a;
        if (!fdk_path_point_at(curve, d, &x, &yy, &a))
            break;
        fdk_canvas_stroke_line(cv, x - cos(a) * 6, yy - sin(a) * 6, x + cos(a) * 6,
                               yy + sin(a) * 6, 3, FDK_RGB(0xff, 0xff, 0xff));
    }
    char line[96];
    snprintf(line, sizeof line, "measured: %.0f px long", len);
    fdk_canvas_draw_text(cv, label, 180, y + 120, line, -1, FDK_RGB(0xe0, 0xe0, 0xe0));
    fdk_path_destroy(curve);

    /* boolean operations: a square without a disc, a gradient fill */
    fdk_path *a = square(370, y, 100, 100), *b = disc(470, y, 45), *out = fdk_path_create();
    fdk_path_boolean(FDK_PATH_DIFFERENCE, a, b, FDK_FILL_NONZERO, out);
    fdk_pattern_stop stops[3] = { { 0, FDK_RGB(0xff, 0x60, 0x60) },
                                  { 0.5, FDK_RGB(0xff, 0xe0, 0x40) },
                                  { 1, FDK_RGB(0x40, 0xff, 0x80) } };
    fdk_pattern *g = fdk_pattern_create_linear(370, y, 470, y + 100, stops, 3,
                                               FDK_PATTERN_EXTEND_PAD);
    fdk_canvas_fill_path_pattern(cv, out, FDK_FILL_NONZERO, g);
    fdk_canvas_stroke_path_cosmetic(cv, b, FDK_RGB(0xff, 0xff, 0xff));
    fdk_canvas_draw_text(cv, label, 370, y + 120, "a boolean difference", -1,
                         FDK_RGB(0xe0, 0xe0, 0xe0));
    fdk_pattern_destroy(g);
    fdk_path_destroy(out);
    fdk_path_destroy(b);
    fdk_path_destroy(a);

    /* a glyph outline as a path, filled with a repeating image pattern */
    fdk_font *big = fdk_font_load_px("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 0, 96);
    if (big) {
        fdk_path *glyph = fdk_path_create();
        if (fdk_font_glyph_path(big, 'A', glyph)) {
            fdk_path_transform(glyph, fdk_matrix_translation(530, y + 95));
            fdk_image img;
            make_picture(&img);
            fdk_pattern *tile = fdk_pattern_create_image(&img, FDK_PATTERN_EXTEND_REPEAT);
            fdk_pattern_set_matrix(tile, fdk_matrix_scaling(0.25, 0.25));
            fdk_canvas_fill_path_pattern(cv, glyph, FDK_FILL_NONZERO, tile);
            fdk_pattern_destroy(tile);
            free(img.pixels);
        }
        fdk_path_destroy(glyph);
        fdk_canvas_draw_text(cv, label, 530, y + 120, "an outline, tiled", -1,
                             FDK_RGB(0xe0, 0xe0, 0xe0));
        fdk_font_destroy(big);
    }
    y += 150;

    /* a perspective view of the picture: the unit square to a trapezoid */
    {
        fdk_image img;
        make_picture(&img);
        double quad[8] = { 10, y, 140, y + 40, 140, y + 120, 10, y + 120 };
        fdk_matrix3 m;
        if (fdk_matrix3_from_quad(quad, &m)) {
            fdk_matrix3 fit = fdk_matrix3_from_affine(fdk_matrix_scaling(1.0 / 32, 1.0 / 32));
            fdk_canvas_draw_image_projective(cv, &img, fdk_matrix3_multiply(m, fit));
        }
        fdk_canvas_draw_text(cv, label, 10, y + 140, "a projective image", -1,
                             FDK_RGB(0xe0, 0xe0, 0xe0));
        free(img.pixels);
    }

    /* a cosmetic grid under a scaled transform stays one pixel thin */
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, 180, y);
    fdk_canvas_scale(cv, 3, 3);
    fdk_path *grid = fdk_path_create();
    for (int i = 0; i <= 10; i++) {
        fdk_path_move_to(grid, i * 10, 0);
        fdk_path_line_to(grid, i * 10, 40);
        fdk_path_move_to(grid, 0, i * 4);
        fdk_path_line_to(grid, 100, i * 4);
    }
    fdk_canvas_stroke_path_cosmetic(cv, grid, FDK_RGB(0x70, 0x70, 0x90));
    fdk_path_destroy(grid);
    fdk_canvas_restore(cv);
    fdk_canvas_draw_text(cv, label, 180, y + 140, "cosmetic strokes under a 3x scale", -1,
                         FDK_RGB(0xe0, 0xe0, 0xe0));

    /* recorded once, replayed beside the original */
    fdk_record *rec = fdk_record_create();
    fdk_canvas_attach_record(cv, rec);
    fdk_canvas_fill_rect(cv, 520, y, 60, 40, FDK_RGB(0xff, 0x60, 0x60));
    fdk_canvas_fill_rect(cv, 550, y + 20, 60, 40, FDK_RGB(0x60, 0xff, 0x80));
    fdk_canvas_set_opacity(cv, 0.5);
    fdk_canvas_fill_circle(cv, 580, y + 30, 25, FDK_RGB(0x60, 0x60, 0xff));
    fdk_canvas_set_opacity(cv, 1);
    fdk_canvas_detach_record(cv);
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, 90, 0);
    fdk_canvas_replay(cv, rec);
    fdk_canvas_restore(cv);
    fdk_record_destroy(rec);
    fdk_canvas_draw_text(cv, label, 520, y + 140, "recorded (left) and replayed (right)", -1,
                         FDK_RGB(0xe0, 0xe0, 0xe0));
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
    fdk_window_desc desc = {
        .title = "FDK path operations",
        .width = W,
        .height = H,
        .app_id = "org.fadeddream.fdk.path_ops",
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_font *label = fdk_font_load_default_px(12);
    fdk_canvas *cv = fdk_window_canvas(win);
    draw(cv, label);
    fdk_window_present(win);
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        if (args.frames > 0 && !args.wait_close && --args.frames == 0)
            break;
        if (!fdk_wait_event(&ev, 16))
            continue;
        do {
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down && ev.as.key.sym == FDK_KEY_ESCAPE)
                fdk_window_request_close(win);
        } while (fdk_next_event(&ev));
    }
    if (args.dump && fdk_canvas_write_ppm(cv, args.dump) != 0)
        fprintf(stderr, "fdk: could not write %s: %s\n", args.dump, fdk_last_error());
    fdk_font_destroy(label);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

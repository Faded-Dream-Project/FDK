/*
 * vector_export — record a picture and write it as SVG (vector export)
 * and PNG.
 *
 * The picture — a rounded card with a gradient, a shadow, a few shapes,
 * a dashed stroke, a clipped strip, a layer at half opacity and a title
 * — is drawn once on an offscreen canvas with an fdk_record attached;
 * the record goes to the SVG file through fdk_record_export_svg (every
 * shape a vector element, the title a <text> element) and the canvas's
 * pixels to a PNG file through fdk_image_save. Open the SVG in a
 * browser or an editor to see it drawn by another program.
 *
 * Usage: ./build/examples/vector_export [out.svg] [out.png] [--font FILE]
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"

#define W 320
#define H 200

static fdk_path *star(double cx, double cy, double r)
{
    fdk_path *p = fdk_path_create();
    for (int i = 0; i < 10; i++) {
        double a = -M_PI / 2 + i * M_PI / 5, rr = i % 2 ? r * 0.45 : r;
        double x = cx + rr * cos(a), y = cy + rr * sin(a);
        if (i)
            fdk_path_line_to(p, x, y);
        else
            fdk_path_move_to(p, x, y);
    }
    fdk_path_close(p);
    return p;
}

static void picture(fdk_canvas *cv, const fdk_font *title)
{
    fdk_path *s = star(250, 110, 34);
    fdk_canvas_clear(cv, 0xFFF0F4F8u);
    /* the card: its shadow, then its gradient */
    fdk_round_box card = { 20, 20, 280, 160, { 16, 16, 16, 16 } };
    fdk_canvas_shadow(cv, card, 4, 6, 8, false, 0x60000000u);
    fdk_gradient sky = { 20, 20, 300, 180, 0xFF1E3A8Au, 0xFF3B82F6u, false };
    fdk_canvas_gradient(cv, card, sky);
    /* shapes on the card */
    fdk_canvas_fill_rect(cv, 40, 40, 60, 40, 0xFFFDE68Au);
    fdk_canvas_draw_rect(cv, 40, 90, 60, 40, 0xFFFDE68Au);
    fdk_canvas_fill_circle(cv, 130, 60, 20, 0xFFFCA5A5u);
    fdk_canvas_stroke_line(cv, 112, 110, 150, 130, 4, 0xFFFDE68Au);
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, 250, 110);
    fdk_canvas_rotate(cv, 0.3);
    fdk_canvas_fill_path(cv, s, FDK_FILL_EVEN_ODD, 0xFFFFFFFFu);
    fdk_canvas_restore(cv);
    fdk_stroke_style dashed = FDK_STROKE_STYLE_INIT;
    dashed.width = 3;
    dashed.cap = FDK_CAP_ROUND;
    double dash[2] = { 8, 6 };
    dashed.dash = dash;
    dashed.dash_count = 2;
    fdk_canvas_stroke_path(cv, s, &dashed, 0xFFFEF3C7u);
    /* a strip clipped to a rounded box */
    fdk_round_box strip = { 40, 140, 160, 24, { 12, 12, 12, 12 } };
    fdk_canvas_push_clip(cv, strip);
    for (int i = 0; i < 16; i++)
        fdk_canvas_fill_rect(cv, 40 + i * 10, 140, 10, 24, i % 2 ? 0xFF93C5FDu : 0xFFBFDBFEu);
    fdk_canvas_pop_clip(cv);
    /* a layer at half opacity: two overlapping discs */
    fdk_canvas_push_layer(cv, 0, 0, W, H);
    fdk_canvas_fill_circle(cv, 230, 155, 16, 0xFFEF4444u);
    fdk_canvas_fill_circle(cv, 250, 155, 16, 0xFF22C55Eu);
    fdk_composite half = FDK_COMPOSITE_INIT;
    half.opacity = 0.5;
    fdk_canvas_pop_layer_ex(cv, &half);
    if (title)
        fdk_canvas_draw_text(cv, title, 40, 32, "Vector export", -1, 0xFF0F172Au);
    fdk_path_destroy(s);
}

int main(int argc, char **argv)
{
    /* plain arguments: [out.svg] [out.png] and --font FILE */
    const char *svg_path = NULL, *png_path = NULL, *font_path = NULL;
    int positional = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--font") && i + 1 < argc) {
            font_path = argv[++i];
        } else if (argv[i][0] != '-') {
            if (positional++ == 0)
                svg_path = argv[i];
            else if (positional == 2)
                png_path = argv[i];
        } else {
            fprintf(stderr, "usage: %s [out.svg] [out.png] [--font FILE.ttf]\n", argv[0]);
            return 2;
        }
    }
    if (!svg_path)
        svg_path = "vector_export.svg";
    if (!png_path)
        png_path = "vector_export.png";
    fdk_font *title = font_path ? fdk_font_load_px(font_path, 0, 18) : fdk_font_load_default_px(18);
    if (!title)
        fprintf(stderr, "vector_export: no title font (%s): the picture has no title\n", fdk_last_error());

    fdk_record *record = fdk_record_create();
    fdk_canvas *cv = fdk_canvas_create(W, H);
    if (!record || !cv) {
        fprintf(stderr, "vector_export: out of memory\n");
        return 1;
    }
    fdk_canvas_attach_record(cv, record);
    picture(cv, title);
    fdk_canvas_detach_record(cv);

    if (!fdk_record_export_svg(record, W, H, svg_path)) {
        fprintf(stderr, "vector_export: cannot write %s: %s\n", svg_path, fdk_last_error());
        return 1;
    }
    fdk_image shot = { W, H, NULL };
    shot.pixels = malloc((size_t)W * H * sizeof *shot.pixels);
    memcpy(shot.pixels, fdk_canvas_pixels(cv), (size_t)W * H * sizeof *shot.pixels);
    int saved = fdk_image_save(&shot, png_path);
    free(shot.pixels);
    if (saved != 0) {
        fprintf(stderr, "vector_export: cannot write %s: %s\n", png_path, fdk_last_error());
        return 1;
    }
    printf("vector_export: %d drawing commands as %s, the pixels as %s\n", fdk_record_count(record), svg_path,
           png_path);

    fdk_canvas_destroy(cv);
    fdk_record_destroy(record);
    fdk_font_destroy(title);
    return 0;
}

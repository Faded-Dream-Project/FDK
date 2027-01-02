/*
 * canvas16 — a canvas with 16 bits per channel: a composition that
 * keeps its depth.
 *
 * Two canvases receive the same drawing: a background gradient under
 * twenty translucent discs composited as layers at half opacity, a
 * blurred glow, a 16-bit picture with a ramp too smooth for 8 bits, and
 * a grey built up by 400 faint fills. The 16-bit canvas keeps every
 * intermediate result at 16 bits; the 8-bit canvas rounds each one as
 * it goes. The example writes the 16-bit canvas as a 16-bit PNG and as
 * its 8-bit view, the 8-bit canvas as a PNG, and prints the grey the two
 * reached: the 8-bit canvas stalls where each faint fill adds less than
 * half a level, the 16-bit canvas goes on towards the grey the fills
 * converge to.
 *
 * Usage: ./build/examples/canvas16 [canvas16.png] [canvas16_view.png] [canvas8.png]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"

#define W 320
#define H 240

static void circle(fdk_path *p, double cx, double cy, double r)
{
    double k = 0.5522847498 * r;
    fdk_path_move_to(p, cx + r, cy);
    fdk_path_cubic_to(p, cx + r, cy + k, cx + k, cy + r, cx, cy + r);
    fdk_path_cubic_to(p, cx - k, cy + r, cx - r, cy + k, cx - r, cy);
    fdk_path_cubic_to(p, cx - r, cy - k, cx - k, cy - r, cx, cy - r);
    fdk_path_cubic_to(p, cx + k, cy - r, cx + r, cy - k, cx + r, cy);
    fdk_path_close(p);
}

static void draw(fdk_canvas *cv, const fdk_image16 *pic)
{
    /* the background: a gradient in 8-bit colours, under the discs */
    fdk_gradient g = { 0, 0, W, H, FDK_RGBA(24, 28, 48, 255),
                       FDK_RGBA(72, 40, 96, 255), false };
    fdk_round_box all = { 0, 0, W, H, { 0, 0, 0, 0 } };
    fdk_canvas_gradient(cv, all, g);

    /* twenty translucent discs, each a layer composited at half opacity:
     * the overlaps accumulate in the backdrop */
    for (int i = 0; i < 20; i++) {
        double cx = 40 + (i % 5) * 55, cy = 40 + (i / 5) * 55;
        fdk_canvas_push_layer(cv, cx - 30, cy - 30, 60, 60);
        fdk_path *p = fdk_path_create();
        circle(p, 30, 30, 24);
        fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO,
                             FDK_RGBA(60 + i * 9, 200 - i * 8, 120 + i * 5, 0x70));
        fdk_path_destroy(p);
        fdk_composite how = { FDK_BLEND_SOURCE_OVER, 0.6, NULL, FDK_MASK_ALPHA, 0, 0 };
        fdk_canvas_pop_layer_ex(cv, &how);
    }

    /* a glow: a white disc, blurred where it stands */
    fdk_canvas_fill_circle(cv, 250, 180, 14, FDK_RGBA(255, 236, 180, 255));
    fdk_canvas_blur(cv, 210, 140, 80, 80, 6);

    /* the 16-bit picture: a ramp whose low bytes move on, at 3/4 alpha */
    fdk_canvas_draw_image16_at(cv, pic, 16, 120, 128, 96);
}

/* the 8-bit view of a canvas as a picture (the view is a copy) */
static int save_view(fdk_canvas *cv, const char *path)
{
    fdk_image img = { fdk_canvas_width(cv), fdk_canvas_height(cv), NULL };
    size_t n = (size_t)img.w * img.h;
    img.pixels = malloc(n * sizeof *img.pixels);
    if (!img.pixels)
        return -1;
    memcpy(img.pixels, fdk_canvas_pixels(cv), n * sizeof *img.pixels);
    int r = fdk_image_save(&img, path);
    free(img.pixels);
    return r;
}

int main(int argc, char **argv)
{
    const char *path16 = argc > 1 ? argv[1] : "canvas16.png";
    const char *path_view = argc > 2 ? argv[2] : "canvas16_view.png";
    const char *path8 = argc > 3 ? argv[3] : "canvas8.png";

    /* a 64x64 picture: red and green climb by one 16-bit step per pixel */
    fdk_image16 pic = { 64, 64, NULL };
    pic.pixels = malloc((size_t)64 * 64 * 4 * sizeof *pic.pixels);
    if (!pic.pixels)
        return 1;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            uint16_t *p = pic.pixels + ((size_t)y * 64 + x) * 4;
            p[0] = (uint16_t)(x * 1024 + y);
            p[1] = (uint16_t)(65535 - y * 1024 - x);
            p[2] = (uint16_t)(x * 512 + y * 512);
            p[3] = 0xc000;
        }

    fdk_canvas *deep = fdk_canvas_create16(W, H);
    fdk_canvas *flat = fdk_canvas_create(W, H);
    if (!deep || !flat) {
        fprintf(stderr, "canvas16: %s\n", fdk_last_error());
        return 1;
    }
    draw(deep, &pic);
    draw(flat, &pic);

    /* the faint grey: 400 fills of grey 128 at alpha 2 over a black box */
    fdk_canvas_fill_rect(deep, 200, 20, 60, 40, FDK_RGBA(0, 0, 0, 255));
    fdk_canvas_fill_rect(flat, 200, 20, 60, 40, FDK_RGBA(0, 0, 0, 255));
    for (int i = 0; i < 400; i++) {
        fdk_canvas_fill_rect(deep, 200, 20, 60, 40, FDK_RGBA(128, 128, 128, 2));
        fdk_canvas_fill_rect(flat, 200, 20, 60, 40, FDK_RGBA(128, 128, 128, 2));
    }
    const uint16_t *s = fdk_canvas_pixels16(deep) + ((size_t)40 * W + 230) * 4;
    fdk_color v = fdk_canvas_pixels(flat)[(size_t)40 * fdk_canvas_stride(flat) + 230];
    printf("canvas16: grey 128 at alpha 2, 400 times: the 16-bit canvas reached "
           "%u (view %u), the 8-bit canvas %u; the fills converge to %u\n",
           s[0], fdk_color_r(fdk_canvas_pixels(deep)[(size_t)40 * W + 230]),
           fdk_color_r(v), (unsigned)(128.0 / 255 * 65535));
    s = fdk_canvas_pixels16(deep) + ((size_t)150 * W + 40) * 4;
    printf("canvas16: the picture at (40, 150) keeps its low bytes: %u %u %u %u\n",
           s[0], s[1], s[2], s[3]);

    if (fdk_canvas_save_png16(deep, path16) != 0) {
        fprintf(stderr, "canvas16: cannot write %s: %s\n", path16, fdk_last_error());
        return 1;
    }
    if (save_view(deep, path_view) != 0 || save_view(flat, path8) != 0) {
        fprintf(stderr, "canvas16: cannot write the views: %s\n", fdk_last_error());
        return 1;
    }
    printf("canvas16: wrote %s (16 bits), %s (its 8-bit view) and %s (8 bits)\n",
           path16, path_view, path8);

    free(pic.pixels);
    fdk_canvas_destroy(deep);
    fdk_canvas_destroy(flat);
    return 0;
}

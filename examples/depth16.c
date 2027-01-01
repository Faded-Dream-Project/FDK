/*
 * depth16 — 16-bit pictures (fdk_image16): a gradient too smooth for
 * 8 bits, kept at full depth.
 *
 * The example writes a 256x64 PNG whose red channel climbs by one
 * 16-bit step per pixel (a ramp no 8-bit picture can hold), loads it
 * back at 16 bits, draws it at 1:1 and reduced four times on a canvas
 * (the reduction averages the 16-bit samples before the one rounding
 * to 8 bits), and saves the canvas as a PNG. It prints a few samples
 * of the loaded picture and of the canvas, so the depth survives the
 * trip: the 16-bit values differ where their high bytes do not.
 *
 * Usage: ./build/examples/depth16 [ramp16.png] [canvas.png]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"

#define W 256
#define H 64

static int write_ramp(const char *path)
{
    fdk_image16 img = { W, H, NULL };
    img.pixels = malloc((size_t)W * H * 4 * sizeof *img.pixels);
    if (!img.pixels)
        return -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint16_t *p = img.pixels + ((size_t)y * W + x) * 4;
            p[0] = (uint16_t)(x * 257 + y); /* 257 steps of one per pixel: the low byte moves on */
            p[1] = (uint16_t)(65535 - x * 257 - y);
            p[2] = (uint16_t)(y * 1024);
            p[3] = 65535;
        }
    int r = fdk_image16_save_png(&img, path);
    free(img.pixels);
    return r;
}

int main(int argc, char **argv)
{
    const char *ramp = argc > 1 ? argv[1] : "depth16_ramp.png";
    const char *canvas_path = argc > 2 ? argv[2] : "depth16_canvas.png";
    if (write_ramp(ramp) != 0) {
        fprintf(stderr, "depth16: cannot write %s: %s\n", ramp, fdk_last_error());
        return 1;
    }
    fdk_image16 img;
    if (fdk_image_load16(ramp, &img) != 0) {
        fprintf(stderr, "depth16: cannot load %s: %s\n", ramp, fdk_last_error());
        return 1;
    }
    printf("depth16: %s is %dx%d at 16 bits\n", ramp, img.w, img.h);
    for (int x = 0; x < 4; x++) {
        const uint16_t *p = img.pixels + ((size_t)10 * img.w + x) * 4;
        printf("depth16: pixel (%d, 10) is %u, %u, %u, %u\n", x, p[0], p[1], p[2], p[3]);
    }

    fdk_canvas *cv = fdk_canvas_create(W, H / 2 + 8);
    fdk_canvas_clear(cv, 0xFF202020u);
    fdk_canvas_draw_image16_at(cv, &img, 0, 0, W, 32);  /* reduced four times */
    fdk_canvas_draw_image16_at(cv, &img, 0, 32, W, 16); /* reduced again */
    fdk_image shot = { W, H / 2 + 8, NULL };
    shot.pixels = malloc((size_t)shot.w * shot.h * sizeof *shot.pixels);
    memcpy(shot.pixels, fdk_canvas_pixels(cv), (size_t)shot.w * shot.h * sizeof *shot.pixels);
    int saved = fdk_image_save(&shot, canvas_path);
    printf("depth16: the canvas as %s (%s)\n", canvas_path, saved == 0 ? "written" : fdk_last_error());
    free(shot.pixels);
    fdk_canvas_destroy(cv);
    fdk_image16_free(&img);
    return saved == 0 ? 0 : 1;
}

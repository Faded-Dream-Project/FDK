/*
 * image_probe — a scripted driver for the FDK image tests: it loads the
 * images given on the command line (or reads a generated test set from
 * FDK_IMG_DIR), draws them into a canvas, and writes a PPM plus the
 * decoded pixel values on stdout for the suite to assert.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"
#include "probe_path.h"

/* FNV-1a over the whole decoded pixel array: the suite asserts this
 * hash, so EVERY pixel must be exact — a stride or bounds bug that
 * corrupts a few pixels mid-row cannot hide behind first/last checks. */
static unsigned long long px_hash(const fdk_image *img)
{
    unsigned long long h = 1469598103934665603ull;
    const unsigned char *b = (const unsigned char *)img->pixels;
    size_t n = (size_t)img->w * (size_t)img->h * 4;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

int main(int argc, char **argv)
{
    (void)argc;
    int fails = 0;
    fdk_canvas *cv = fdk_canvas_create(256, 128);
    int x = 0;
    for (int i = 1; i < argc; i++) {
        fdk_image img;
        if (fdk_image_load(argv[i], &img) != 0) {
            printf("load %s: FAIL %s\n", argv[i], fdk_last_error());
            fails++;
            continue;
        }
        printf("load %s: ok %dx%d p00=%08x p01=%08x plast=%08x "
               "hash=%016llx\n",
               argv[i], img.w, img.h, img.pixels[0],
               img.w > 1 ? img.pixels[1] : 0,
               img.pixels[(size_t)(img.h - 1) * img.w + img.w - 1],
               px_hash(&img));
        fdk_canvas_draw_image(cv, &img, x, 0);
        x += img.w + 2;
        fdk_image_free(&img);
    }
    fdk_canvas_write_ppm(cv, probe_path("image_probe.ppm"));
    fdk_canvas_destroy(cv);
    return fails != 0;
}

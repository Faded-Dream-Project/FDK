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
        printf("load %s: ok %dx%d p00=%08x p01=%08x plast=%08x\n",
               argv[i], img.w, img.h, img.pixels[0],
               img.w > 1 ? img.pixels[1] : 0,
               img.pixels[(size_t)(img.h - 1) * img.w + img.w - 1]);
        fdk_canvas_draw_image(cv, &img, x, 0);
        x += img.w + 2;
        fdk_image_free(&img);
    }
    fdk_canvas_write_ppm(cv, "/tmp/image_probe.ppm");
    fdk_canvas_destroy(cv);
    return fails != 0;
}

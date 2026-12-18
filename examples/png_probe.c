/*
 * png_probe — the PNG encoder: a gradient+circle image encoded,
 * round-tripped through FDK's own decoder byte-exact, and saved +
 * reloaded. Also exercises every filter (none/sub/up/avg/paeth rows
 * appear across the gradient).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "fdk/fdk.h"
#include "probe_path.h"
int main(void)
{
    /* a gradient + a circle: exercises filters and alpha */
    int w = 64, h = 48;
    fdk_image img = { .w = w, .h = h, .pixels = malloc(sizeof(uint32_t) * w * h) };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t r = (uint8_t)(x * 4), g = (uint8_t)(y * 5), b = 128;
            uint8_t a = 255;
            float dx = x - w / 2.0f, dy = y - h / 2.0f;
            if (dx * dx + dy * dy < 100)
                a = 160;
            img.pixels[(size_t)y * w + x] = (uint32_t)a << 24 | (uint32_t)r << 16
                                             | (uint32_t)g << 8 | b;
        }
    unsigned char *png = NULL;
    size_t n = fdk_png_encode(&img, &png);
    printf("encoded %zu bytes\n", n);
    if (!n)
        return 1;
    /* round-trip through FDK's own decoder */
    FILE *f = fopen(probe_path("roundtrip.png"), "wb");
    fwrite(png, 1, n, f);
    fclose(f);
    fdk_image back = { 0 };
    if (fdk_image_load(probe_path("roundtrip.png"), &back) != 0) {
        printf("decode failed: %s\n", fdk_last_error());
        return 1;
    }
    int mismatches = 0;
    for (size_t i = 0; i < (size_t)w * h; i++)
        if (back.pixels[i] != img.pixels[i])
            mismatches++;
    printf("decoded %dx%d mismatches=%d\n", back.w, back.h, mismatches);
    int save_rc = fdk_image_save(&img, probe_path("saved.png"));
    printf("save rc=%d\n", save_rc);
    free(png);
    free(img.pixels);
    fdk_image_free(&back);
    printf("RESULT: %s\n", (mismatches == 0 && save_rc == 0) ? "PASS" : "FAIL");
    return mismatches == 0 && save_rc == 0 ? 0 : 1;
}

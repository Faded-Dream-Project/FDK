/*
 * FDK test — the default-font picker fast path (test-only tool).
 * Generates no files itself: run it with FDK_FONT_PATH pointing at a
 * directory with thousands of fonts and one dejavu-named DejaVu Sans.
 * It times fdk_font_load_default and asserts the family picked.
 *
 * Usage: font_speed_test   (expects FDK_FONT_PATH set)
 *
 * Prints "font: <family> <style> in <ms> ms"; exit 0 = a font picked
 * (the suite asserts the family for its crafted directories).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fdk/fdk.h"

int main(void)
{
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    fdk_font *f = fdk_font_load_default(16);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (!f) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    long ms = (t1.tv_sec - t0.tv_sec) * 1000
              + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    fdk_font_info info;
    fdk_font_get_info(f, &info);
    printf("font: %s %s in %ld ms\n", info.family, info.style, ms);
    fdk_font_destroy(f);
    return info.family[0] != '\0' ? 0 : 1; /* the suite checks the name */
}

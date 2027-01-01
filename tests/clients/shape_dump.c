/*
 * shape_dump.c — a probe: one string shaped by the built-in engine and
 * by libharfbuzz (the reference, tests/hbref.h) in one font, glyph by
 * glyph (id, cluster, advance, offsets), for reading a difference by
 * hand. Right-to-left text comes back from HarfBuzz in visual order and
 * is printed reversed to match the built-in engine's logical order.
 *
 * usage: shape_dump FONT TEXT
 */
#include <fdk/fdk.h>

#include "../hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_G 512

static void dump(const char *who, const fdk_shaped_glyph *g, int n)
{
    printf("%s (%d glyphs):\n", who, n);
    for (int i = 0; i < n; i++)
        printf("  %3d: gid %5u  cluster %3u  advance %6d  offset (%5d, %5d)\n", i, g[i].gid,
               g[i].cluster, g[i].x_advance, g[i].x_offset, g[i].y_offset);
}

/* the right-to-left blocks of the test corpus (Hebrew, Arabic, Syriac,
 * Thaana) */
static int rtl_text(const char *text)
{
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        uint32_t u;
        if (*p < 0x80) {
            u = *p++;
        } else if ((p[0] & 0xe0) == 0xc0) {
            u = (uint32_t)((p[0] & 0x1f) << 6) | (p[1] & 0x3f);
            p += 2;
        } else if ((p[0] & 0xf0) == 0xe0) {
            u = (uint32_t)((p[0] & 0x0f) << 12) | (uint32_t)((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
            p += 3;
        } else {
            u = (uint32_t)((p[0] & 0x07) << 18) | (uint32_t)((p[1] & 0x3f) << 12) |
                (uint32_t)((p[2] & 0x3f) << 6) | (p[3] & 0x3f);
            p += 4;
        }
        if ((u >= 0x0590 && u <= 0x08ff) || (u >= 0xfb1d && u <= 0xfb4f) ||
            (u >= 0x10800 && u <= 0x10fff) || (u >= 0x1e800 && u <= 0x1efff))
            return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: shape_dump FONT TEXT\n");
        return 2;
    }
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_font *f = fdk_font_load(argv[1], 0, 20);
    if (!f) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_shaped_glyph a[MAX_G], b[MAX_G];
    fdk_set_shaper(FDK_SHAPER_BUILTIN);
    int na = (int)fdk_font_shape(f, argv[2], -1, a, MAX_G, 0);
    fdk_set_shaper(FDK_SHAPER_AUTO);
    dump("built-in", a, na);
    if (hbref_available()) {
        int nb = hbref_shape(argv[1], 0, 20, argv[2], NULL, NULL, 0, false, b, MAX_G);
        if (rtl_text(argv[2]))
            for (int i = 0; i < nb / 2; i++) {
                fdk_shaped_glyph t = b[i];
                b[i] = b[nb - 1 - i];
                b[nb - 1 - i] = t;
            }
        dump("harfbuzz", b, nb);
    } else {
        printf("harfbuzz: not installed\n");
    }
    fdk_font_destroy(f);
    fdk_shutdown();
    return 0;
}

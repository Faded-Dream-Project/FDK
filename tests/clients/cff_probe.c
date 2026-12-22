/* cff_probe.c — can fdk_font_load + rasterise an .otf end to end? */
#include <stdio.h>
#include <string.h>
#include "fdk/fdk.h"

static int coverage(fdk_font *f)
{
    /* rasterise 'A' and measure non-black coverage */
    fdk_canvas *c = fdk_canvas_create(64, 64);
    if (!c)
        return -1;
    fdk_canvas_clear(c, 0xff000000u);
    fdk_canvas_draw_text(c, f, 4, 40, "A", 1, 0xffffffffu);
    const uint32_t *px = (const uint32_t *)fdk_canvas_pixels(c);
    int lit = 0;
    for (int i = 0; i < 64 * 64; i++)
        if ((px[i] & 0x00ffffffu) != 0)
            lit++;
    fdk_canvas_destroy(c);
    return lit;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: %s font.otf [more.otf ...]\n", argv[0]);
        return 2;
    }
    int fails = 0;
    for (int i = 1; i < argc; i++) {
        fdk_font *f = fdk_font_load_px(argv[i], 0, 24);
        if (!f) {
            printf("cff: %s LOAD FAIL: %s\n", argv[i], fdk_last_error());
            fails++;
            continue;
        }
        int cov = coverage(f);
        fdk_font_info info;
        fdk_font_get_info(f, &info);
        printf("cff: %s loaded family='%s' coverage(A)=%d\n",
               argv[i], info.family, cov);
        if (cov <= 0) {
            printf("cff: FAIL — the glyph rasterised empty\n");
            fails++;
        }
        fdk_font_destroy(f);
    }
    printf("cff: %s (%d fail)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}

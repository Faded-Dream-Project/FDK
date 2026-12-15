/* cff_outline_dbg.c — print the rasterisation span of a test string
 * to see whether CFF outlines come out at all. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "fdk/fdk.h"

int main(int argc, char **argv)
{
    (void)argc;
    fdk_font *f = fdk_font_load_px(argv[1], 0, 24);
    if (!f) {
        printf("load fail: %s\n", fdk_last_error());
        return 1;
    }
    fdk_canvas *c = fdk_canvas_create(200, 40);
    fdk_canvas_clear(c, 0xff000000u);
    const char *env = getenv("CFF_TXT");
    const char *txt = env ? env : "HAMBURGEFONSTIV";
    fdk_canvas_draw_text(c, f, 0, 30, txt, (int)strlen(txt), 0xffffffffu);
    const uint32_t *px = (const uint32_t *)fdk_canvas_pixels(c);
    int lit = 0, minx = 999, maxx = -1;
    for (int i = 0; i < 200 * 40; i++)
        if (px[i] & 0xffffffu) {
            lit++;
            int x = i % 200;
            if (x < minx)
                minx = x;
            if (x > maxx)
                maxx = x;
        }
    printf("lit=%d span x=[%d..%d]\n", lit, minx, maxx);
    fdk_canvas_destroy(c);
    fdk_font_destroy(f);
    return 0;
}

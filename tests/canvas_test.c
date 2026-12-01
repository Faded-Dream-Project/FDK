/*
 * FDK canvas/renderer unit test — pure software, no display needed.
 * Compiled and run by tests/selftest.py against libfdk.a.
 */
#include <fdk/fdk.h>
#include <stdio.h>

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fprintf(stderr, "canvas_test: FAILED at %s:%d: %s\n", __FILE__, \
                    __LINE__, #cond);                                      \
            return 1;                                                      \
        }                                                                  \
    } while (0)

int main(void)
{
    fdk_canvas *cv = fdk_canvas_create(200, 100);
    CHECK(cv);
    CHECK(fdk_canvas_width(cv) == 200 && fdk_canvas_height(cv) == 100);
    CHECK(fdk_canvas_stride(cv) == 200);

    /* clear + opaque fill */
    fdk_canvas_clear(cv, FDK_RGB(10, 20, 30));
    CHECK(fdk_canvas_pixels(cv)[0] == FDK_RGB(10, 20, 30));
    fdk_canvas_fill_rect(cv, 10, 10, 50, 40, FDK_RGB(200, 100, 50));
    CHECK(fdk_canvas_pixels(cv)[10 * 200 + 11] == FDK_RGB(200, 100, 50));
    CHECK(fdk_canvas_pixels(cv)[10 * 200 + 9] == FDK_RGB(10, 20, 30));
    CHECK(fdk_canvas_pixels(cv)[10 * 200 + 61] == FDK_RGB(10, 20, 30));
    CHECK(fdk_canvas_pixels(cv)[50 * 200 + 11] == FDK_RGB(10, 20, 30));

    /* blending: 50% red over opaque black = half red, still opaque */
    fdk_canvas_fill_rect(cv, 0, 55, 200, 10, FDK_RGB(0, 0, 0));
    fdk_canvas_fill_rect(cv, 0, 60, 200, 1, FDK_RGBA(255, 0, 0, 128));
    CHECK(fdk_canvas_pixels(cv)[60 * 200] == FDK_RGBA(128, 0, 0, 255));

    /* line */
    fdk_canvas_draw_line(cv, 0, 0, 199, 0, FDK_RGB(255, 255, 255));
    CHECK(fdk_canvas_pixels(cv)[100] == FDK_RGB(255, 255, 255));

    /* circle: center filled, far corner not */
    fdk_canvas_clear(cv, FDK_RGB(0, 0, 0));
    fdk_canvas_fill_circle(cv, 100, 50, 30, FDK_RGB(0, 255, 0));
    CHECK(fdk_canvas_pixels(cv)[50 * 200 + 100] == FDK_RGB(0, 255, 0));
    CHECK(fdk_canvas_pixels(cv)[0] == FDK_RGB(0, 0, 0));
    /* the anti-aliased ring runs through this pixel's centre: it is covered
     * but for its two outer corners (a hair over one pixel from the centre) */
    fdk_canvas_draw_circle(cv, 100, 50, 45, FDK_RGB(0, 0, 255));
    CHECK(fdk_color_b(fdk_canvas_pixels(cv)[50 * 200 + 145]) >= 250);
    CHECK(fdk_color_g(fdk_canvas_pixels(cv)[50 * 200 + 145]) <= 5);
    CHECK(fdk_color_r(fdk_canvas_pixels(cv)[50 * 200 + 145]) == 0);
    CHECK(fdk_canvas_pixels(cv)[50 * 200 + 120] == FDK_RGB(0, 255, 0));

    /* clip rect confines drawing */
    fdk_canvas_set_clip(cv, 20, 20, 10, 10);
    fdk_canvas_fill_rect(cv, 0, 0, 200, 100, FDK_RGB(255, 255, 255));
    CHECK(fdk_canvas_pixels(cv)[0] == FDK_RGB(0, 0, 0));
    CHECK(fdk_canvas_pixels(cv)[25 * 200 + 25] == FDK_RGB(255, 255, 255));
    fdk_canvas_set_clip(cv, 0, 0, 0, 0);
    fdk_canvas_fill_rect(cv, 0, 0, 200, 100, FDK_RGB(1, 2, 3));
    CHECK(fdk_canvas_pixels(cv)[0] == FDK_RGB(1, 2, 3));

    /* text in pure black draws on an offscreen canvas with nothing set up
     * first (no fdk_init, no gamma call): the text tables are keyed by the
     * text color's luminance, and black's is 0 — the value a static key
     * starts with, so black once found a never-built table and drew nothing.
     * A second color in the same table bucket must rebuild it for itself. */
    fdk_font *font = fdk_font_load_default_px(16);
    if (!font)
        fprintf(stderr, "canvas_test: no font found, text checks skipped\n");
    else {
        fdk_canvas_clear(cv, FDK_RGB(255, 255, 255));
        fdk_canvas_draw_text(cv, font, 10, 30, "Ill1|", -1, FDK_RGB(0, 0, 0));
        int black = 0;
        for (int i = 0; i < 200 * 100; i++)
            black += fdk_canvas_pixels(cv)[i] == FDK_RGB(0, 0, 0);
        CHECK(black > 20);
        fdk_canvas_clear(cv, FDK_RGB(255, 255, 255));
        fdk_canvas_draw_text(cv, font, 10, 30, "Ill1|", -1, FDK_RGB(30, 0, 0));
        int darkred = 0;
        for (int i = 0; i < 200 * 100; i++)
            darkred += fdk_canvas_pixels(cv)[i] == FDK_RGB(30, 0, 0);
        CHECK(darkred > 20);
        fdk_canvas_clear(cv, FDK_RGB(255, 255, 255));
        fdk_canvas_draw_text(cv, font, 10, 30, "Ill1|", -1, FDK_RGB(0, 0, 0));
        black = 0;
        for (int i = 0; i < 200 * 100; i++)
            black += fdk_canvas_pixels(cv)[i] == FDK_RGB(0, 0, 0);
        CHECK(black > 20);
        fdk_font_destroy(font);
    }

    fdk_canvas_destroy(cv);
    printf("canvas_test: OK\n");
    return 0;
}

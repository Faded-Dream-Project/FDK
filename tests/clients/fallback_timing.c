/*
 * fallback_timing — what the system fallback costs: the first draw of
 * a script the font lacks (the system's font files are read once),
 * a second script afterwards, and a repeat (served from the loaded
 * fonts). Prints the fonts chosen.
 */
#define _POSIX_C_SOURCE 200809L
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static const char *family(const fdk_font *f)
{
    static fdk_font_info info;
    fdk_font_get_info(f, &info);
    return info.family;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1]
                                : "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    int px = argc > 2 ? atoi(argv[2]) : 20;
    fdk_canvas *cv = fdk_canvas_create(400, 100);
    fdk_font *f = fdk_font_load_px(path, 0, px);
    if (!cv || !f) {
        printf("fallback_timing: cannot start\n");
        return 1;
    }
    static const struct {
        const char *name, *text;
    } steps[] = {
        {"latin", "A"}, {"cjk", "\xe4\xb8\xad"}, {"emoji", "\xf0\x9f\x98\x80"},
        {"arabic", "\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a"}, {"cyrillic", "\xd0\x9f\xd1\x80"},
        {"cjk again", "\xe6\x97\xa5\xe6\x9c\xac"}, {"mixed", "A\xe4\xb8\xad\xf0\x9f\x98\x80" "B"},
    };
    for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        double t0 = now_ms();
        int w = fdk_canvas_draw_text(cv, f, 4, 60, steps[i].text, -1, 0xffffffff);
        double dt = now_ms() - t0;
        const fdk_font *for_cp = fdk_font_for(f, (uint32_t)*(unsigned char *)steps[i].text);
        printf("%-10s %7.2f ms width %d (first cp font: %s)\n", steps[i].name, dt, w,
               for_cp == f ? "primary" : family(for_cp));
    }
    uint32_t cps[] = {'A', 0x4E2D, 0x1F600, 0x65E5, 0x0639, 0x041F, 0x0301, 0x378};
    for (size_t i = 0; i < sizeof cps / sizeof cps[0]; i++) {
        const fdk_font *which = fdk_font_for(f, cps[i]);
        printf("U+%04X covers=%d font=%s\n", cps[i], fdk_font_covers(f, cps[i]),
               which == f ? "primary" : family(which));
    }
    fdk_font_destroy(f);
    fdk_canvas_destroy(cv);
    return 0;
}

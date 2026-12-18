/* Shaping unit test: the harfbuzz path (when the library is present)
 * cross-validated against the built-in pipeline, plus the fallback
 * path (run as a child with FDK_DISABLE_HARFBUZZ=1 so the dlopen is
 * never attempted). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "fdk/fdk.h"
#include "fdk/fdk_unicode.h"

static int fails;

static void check(const char *name, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok)
        fails++;
}

/* the built-in Arabic pipeline: contextual forms, then the RTL
 * reorder — the visual string draw_text receives */
static bool arabic_visual(const char *logical, char *out, size_t cap)
{
    char shaped[128];
    size_t n = fdk_shape_arabic(logical, shaped, sizeof shaped);
    if (!n)
        return false;
    return fdk_bidi_reorder(shaped, out, cap) != 0;
}

static void test_common(bool hb_path, fdk_font *f)
{
    fdk_shaped_glyph gs[64];

    /* structure: gids, advances, clusters */
    size_t n = fdk_font_shape(f, "AVi", -1, gs, 64, FDK_SHAPE_VISUAL);
    check("shape: one glyph per ASCII letter with clusters",
          n == 3 && gs[0].gid && gs[1].gid && gs[2].gid
          && gs[0].cluster == 0 && gs[1].cluster == 1
          && gs[2].cluster == 2 && gs[0].x_advance > 0);
    n = fdk_font_shape(f, "", 0, gs, 64, 0);
    check("shape: empty input", n == 0);

    /* the Arabic cross-validation: harfbuzz on the logical string
     * must agree with harfbuzz on our pipeline's visual output (the
     * presentation forms our shaper picks, in the order our reorder
     * produces); on the fallback path, the visual presentation
     * forms still shape to the same glyph count */
    const char *word = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7"; /* مرحبا */
    char visual[128];
    check("shape: arabic pipeline visualizes", arabic_visual(word, visual,
                                                             sizeof visual));
    if (hb_path) {
        fdk_shaped_glyph a[64], b[64];
        size_t na = fdk_font_shape(f, word, -1, a, 64, 0);
        size_t nb = fdk_font_shape(f, visual, -1, b, 64, FDK_SHAPE_VISUAL);
        bool same = na == nb && na == 5;
        for (size_t i = 0; same && i < na; i++)
            same = a[i].gid == b[i].gid && a[i].x_advance == b[i].x_advance;
        check("shape: harfbuzz agrees with the built-in arabic pipeline",
              same);
    } else {
        fdk_shaped_glyph b[64];
        size_t nb = fdk_font_shape(f, visual, -1, b, 64, FDK_SHAPE_VISUAL);
        check("shape: fallback draws the visual presentation forms",
              nb == 5);
    }

    /* drawing: the shaped run draws ink and advances the pen */
    fdk_canvas *cv = fdk_canvas_create(200, 60);
    if (cv) {
        fdk_canvas_fill_rect(cv, 0, 0, 200, 60, FDK_RGBA(0, 0, 0, 255));
        int pen = fdk_canvas_draw_text(cv, f, 8, 40, "AV", -1,
                                       FDK_RGBA(255, 255, 255, 255));
        int ink = 0;
        const fdk_color *px = fdk_canvas_pixels(cv);
        for (size_t i = 0; i < 200 * 60; i++)
            if (fdk_color_r(px[i]) > 40)
                ink++;
        check("draw_text renders and advances", pen > 8 && ink > 50);
        fdk_canvas_destroy(cv);
    }
}

int main(int argc, char **argv)
{
    bool fallback_child = argc > 1 && strcmp(argv[1], "--fallback") == 0;
    fdk_font *f = fdk_font_load_default(24);
    if (!f) {
        printf("hbshape_test: no font\n");
        return 1;
    }
    bool hb = fdk_harfbuzz_available();
    if (fallback_child) {
        test_common(false, f);
        fdk_font_destroy(f);
        printf("hbshape_test: fallback %s (%d failures)\n",
               fails ? "FAILED" : "ok", fails);
        return fails ? 1 : 0;
    }
    test_common(true, f);
    fdk_font_destroy(f);
    printf("harfbuzz available: %d\n", hb ? 1 : 0);
    if (!hb)
        printf("hbshape_test: harfbuzz absent, cross-validation skipped\n");

    /* run the fallback path as a child: the dlopen attempt is cached
     * per process, so it needs its own */
    pid_t pid = fork();
    if (pid == 0) {
        setenv("FDK_DISABLE_HARFBUZZ", "1", 1);
        execl(argv[0], argv[0], "--fallback", (char *)NULL);
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    check("fallback child passes", status == 0);
    if (WIFEXITED(status) && WEXITSTATUS(status) != 0)
        fails++;

    printf(fails ? "hbshape_test: %d FAILURES\n"
                 : "hbshape_test: all shaping checks passed\n",
           fails);
    return fails ? 1 : 0;
}

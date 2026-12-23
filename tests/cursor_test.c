/*
 * cursor_test — unit test for the built-in Xcursor theme loader.
 *
 * Run with the generated test theme on the search path:
 *   XCURSOR_PATH=<icons root> XCURSOR_THEME=FDKCursor XCURSOR_SIZE=24
 * The test theme gives every shape a unique solid color, a known
 * hotspot and two nominal sizes (24, 32), so best-size selection,
 * chunk parsing, hotspot and pixel data are all checked. A second
 * theme (FDKCursorChild) exercises the Inheritance= chain.
 */
#define _GNU_SOURCE /* setenv */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static void check(const char *what, bool ok)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

static uint32_t px(const fdk_cursor_image *img, int x, int y)
{
    return img->argb[y * img->width + x];
}

int main(void)
{
    /* XCURSOR_PATH/XCURSOR_THEME/XCURSOR_SIZE are set by the caller;
     * the missing-theme section below replaces the path, so keep it */
    char path_env[512];
    snprintf(path_env, sizeof(path_env), "%s",
             getenv("XCURSOR_PATH") ? getenv("XCURSOR_PATH") : "");
    const struct {
        fdk_cursor shape;
        const char *file;
        uint32_t rgb; /* solid interior color */
        int hx, hy;   /* hotspot at size 24 */
    } want[] = {
        { FDK_CURSOR_DEFAULT,     "left_ptr", 0xE03030, 3, 2 },
        { FDK_CURSOR_TEXT,        "text", 0x30E030, 11, 11 },
        { FDK_CURSOR_POINTER,     "pointer", 0x3030E0, 7, 3 },
        { FDK_CURSOR_WAIT,        "wait", 0xE030E0, 11, 12 },
        { FDK_CURSOR_RESIZE_NS,   "sb_v_double_arrow", 0xE08030, 11, 11 },
        { FDK_CURSOR_NOT_ALLOWED, "not-allowed", 0x909090, 11, 11 },
    };

    /* best-size pick: XCURSOR_SIZE=24 must select the 24 chunks */
    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        const fdk_cursor_image *img = fdk__cursor_load(want[i].shape);
        char label[128];
        snprintf(label, sizeof(label), "%s loads from theme", want[i].file);
        check(label, img != NULL);
        if (!img)
            continue;
        snprintf(label, sizeof(label), "%s is 24x24 (closest size)",
                 want[i].file);
        check(label, img->width == 24 && img->height == 24);
        snprintf(label, sizeof(label), "%s hotspot %d,%d", want[i].file,
                 want[i].hx, want[i].hy);
        check(label, img->xhot == want[i].hx && img->yhot == want[i].hy);
        snprintf(label, sizeof(label), "%s solid interior color", want[i].file);
        check(label, (px(img, 2, 20) & 0xFFFFFF) == want[i].rgb
                       && (px(img, 20, 2) & 0xFFFFFF) == want[i].rgb);
        snprintf(label, sizeof(label), "%s transparent corner", want[i].file);
        check(label, px(img, 23, 0) >> 24 == 0);
        snprintf(label, sizeof(label), "%s diagonal accent pixel",
                 want[i].file);
        check(label, (px(img, 10, 10) & 0xFFFFFF)
                         == (0xFFFFFFu ^ (want[i].rgb & 0xFFFFFFu)));
    }

    /* NONE never needs an image */
    check("FDK_CURSOR_NONE has no image",
          fdk__cursor_load(FDK_CURSOR_NONE) == NULL);
    /* out of range is rejected */
    check("out-of-range shape rejected",
          fdk__cursor_load((fdk_cursor)-1) == NULL
              && fdk__cursor_load(FDK_CURSOR_COUNT) == NULL);

    /* Inheritance=: the child theme only has "text"; everything else
     * comes from its parent */
    setenv("XCURSOR_THEME", "FDKCursorChild", 1);
    fdk__cursor_shutdown();
    check("child theme's own text loads",
          fdk__cursor_load(FDK_CURSOR_TEXT) != NULL);
    check("inherited left_ptr loads through the chain",
          fdk__cursor_load(FDK_CURSOR_DEFAULT) != NULL);

    /* missing theme: nothing loads, no crash */
    setenv("XCURSOR_PATH", "/nonexistent-fdk-test", 1);
    fdk__cursor_shutdown();
    check("missing theme loads nothing",
          fdk__cursor_load(FDK_CURSOR_TEXT) == NULL);

    /* truncated image chunks: the TOC is complete and points at a
     * chunk whose 36-byte header starts inside the file but extends
     * past EOF. The loader must reject both cut depths cleanly —
     * reading w/h/hotspot past the buffer is the bug this pins (the
     * sanitizer suite fails on it if the bounds check regresses). */
    setenv("XCURSOR_PATH", path_env, 1);
    setenv("XCURSOR_THEME", "FDKCursorTrunc", 1);
    fdk__cursor_shutdown();
    check("truncated chunk header rejected (hotspot past EOF)",
          fdk__cursor_load(FDK_CURSOR_TEXT) == NULL);
    check("truncated chunk rejected (delay byte past EOF)",
          fdk__cursor_load(FDK_CURSOR_DEFAULT) == NULL);

    printf("%s: %d failure(s)\n",
           failures ? "CURSOR TEST FAILED" : "cursor_test: OK", failures);
    return failures ? 1 : 0;
}

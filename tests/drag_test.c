/*
 * drag_test.c — the CSD drag geometry unit test (no display needed).
 *
 * fdk__drag_rect is the shared arithmetic both manual-drag backends
 * (X11 without a WM, Win32) run on every pointer position: the test
 * pins every direction's rect for a known press, the clamps biting,
 * and the pinned-corner rule for the left/top edges.
 *
 * Build & run (from the repo root):
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude -Ivendor \
 *       -D_GNU_SOURCE tests/drag_test.c src/drag.c -o build/drag_test \
 *       $(pkg-config --cflags --libs 2>/dev/null) -lm
 * (drag.c needs deco.c's fdk__deco_metrics only when windows exist;
 * the test drives fdk__drag_rect directly, so the geometry alone is
 * exercised — link drag.c against deco.c is not required because
 * fdk__drag_begin is never called without a window.)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the header pulls the fdk_window struct; only the drag math is under
 * test, so the definitions it references stay stubbed */
#include "fdk_internal.h"

static int failures;

static void expect(const char *what, const fdk__drag *d, int px, int py,
                   int ex, int ey, int ew, int eh)
{
    int x, y, w, h;
    fdk__drag_rect(d, px, py, &x, &y, &w, &h);
    if (x != ex || y != ey || w != ew || h != eh) {
        failures++;
        printf("FAIL %s at pointer (%d,%d): got (%d,%d %dx%d) want "
               "(%d,%d %dx%d)\n",
               what, px, py, x, y, w, h, ex, ey, ew, eh);
    } else {
        printf("ok   %s at (%d,%d) -> (%d,%d %dx%d)\n", what, px, py, x, y, w,
               h);
    }
}

int main(void)
{
    /* a 200x150 window at (100,100), pressed at root (140,130), 40x30
     * inside it, minimum 50x40: every direction is checked against
     * hand-computed rects */
    fdk__drag d;
    memset(&d, 0, sizeof(d));
    d.press_root_x = 140;
    d.press_root_y = 130;
    d.base_x = 100;
    d.base_y = 100;
    d.base_w = 200;
    d.base_h = 150;
    d.min_w = 50;
    d.min_h = 40;

    /* pointer moved +60,+45 from the press */
    d.act = FDK__DECO_ACT_MOVE;
    expect("move", &d, 200, 175, 160, 145, 200, 150);

    d.act = FDK__DECO_ACT_RESIZE_E;
    expect("resize E", &d, 200, 175, 100, 100, 260, 150);

    d.act = FDK__DECO_ACT_RESIZE_S;
    expect("resize S", &d, 200, 175, 100, 100, 200, 195);

    d.act = FDK__DECO_ACT_RESIZE_SE;
    expect("resize SE", &d, 200, 175, 100, 100, 260, 195);

    d.act = FDK__DECO_ACT_RESIZE_W;
    expect("resize W", &d, 200, 175, 160, 100, 140, 150);

    d.act = FDK__DECO_ACT_RESIZE_N;
    expect("resize N", &d, 200, 175, 100, 145, 200, 105);

    /* the pinning edges: the window's opposite corner stays put */
    d.act = FDK__DECO_ACT_RESIZE_NW;
    expect("resize NW", &d, 200, 175, 160, 145, 140, 105);

    d.act = FDK__DECO_ACT_RESIZE_NE;
    expect("resize NE", &d, 200, 175, 100, 145, 260, 105);

    d.act = FDK__DECO_ACT_RESIZE_SW;
    expect("resize SW", &d, 200, 175, 160, 100, 140, 195);

    /* far drags that still do not reach the minimum: no clamp, no
     * pin — the moving corner simply follows the pointer */
    d.act = FDK__DECO_ACT_RESIZE_NW;
    expect("NW far", &d, 200, 20, 160, -10, 140, 260);

    d.act = FDK__DECO_ACT_RESIZE_W;
    expect("W far", &d, 20, 175, -20, 100, 320, 150);

    d.act = FDK__DECO_ACT_RESIZE_S;
    expect("S clamp", &d, 200, -4000, 100, 100, 200, 40);

    /* a clamp that bites on the pinned axis: the moving corner stops
     * at the minimum and the pinned corner stays exactly where it was
     * (ny = base_y + base_h - min_h) — for the N edges the pointer
     * must be dragged BELOW the window, shrinking it to nothing */
    d.act = FDK__DECO_ACT_RESIZE_N;
    expect("N clamp", &d, 200, 4000, 100, 210, 200, 40);

    d.act = FDK__DECO_ACT_RESIZE_NW;
    expect("NW clamp", &d, 4000, 4000, 250, 210, 50, 40);

    printf("%s: %d failures\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}

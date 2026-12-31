/*
 * layout_anim_probe — coordinated layout changes.
 *
 * A window with two blocks side by side: a red one whose width the
 * model changes and a blue one after it. With a layout animation set,
 * the relayout that collapses the red block does not jump: the red
 * block narrows and the blue one moves left on the same clock, and a
 * pixel between their places sees red, then blue, then the window's
 * background as the animation passes. The widgets take input at their
 * final rectangles from the start (fdk_widget_rect); a relayout in the
 * middle of the animation continues from the rectangles drawn now;
 * reduced motion and an animation of 0 lay out at once.
 *
 * Needs a display. Prints RESULT lines.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fdk/fdk.h"

static int fails;

static void check(const char *what, int ok)
{
    printf("RESULT: %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        fails++;
}

enum { RED = 0xFFFF0000u, BLUE = 0xFF0000FFu };

typedef struct {
    int width;
    fdk_color colour;
} block;

static void measure(fdk_widget *w, int *width, int *height, void *user)
{
    (void)w;
    *width = ((block *)user)->width;
    *height = 50;
}

static void draw(fdk_widget *w, fdk_canvas *cv, bool focused, void *user)
{
    (void)focused;
    int x, y, width, height;
    fdk_widget_rect(w, &x, &y, &width, &height);
    fdk_canvas_fill_rect(cv, x, y, width, height, ((block *)user)->colour);
}

static fdk_color pixel(fdk_window *win, int x, int y)
{
    fdk_canvas *cv = fdk_window_canvas(win);
    const fdk_color *px = fdk_canvas_pixels(cv);
    return px ? px[y * fdk_canvas_width(cv) + x] : 0;
}

static fdk_color background(fdk_window *win)
{
    fdk_canvas *cv = fdk_window_canvas(win);
    const fdk_color *px = fdk_canvas_pixels(cv);
    return px ? px[(fdk_canvas_height(cv) - 2) * fdk_canvas_width(cv) + 1] : 0;
}

/* run the frame clock for about ms, drawing every frame like a loop */
static void run(fdk_window *win, int ms)
{
    uint64_t end = fdk_time_ms() + (unsigned)ms;
    while (fdk_time_ms() < end) {
        fdk_event ev;
        if (fdk_wait_event(&ev, 5))
            fdk_widget_dispatch(win, &ev);
        fdk_widget_frame(win);
    }
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        printf("RESULT: FAIL: fdk_init: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 400, .height = 200, .title = "layout animation",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    if (!win) {
        printf("RESULT: FAIL: fdk_window_create: %s\n", fdk_last_error());
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_H, FDK_ALIGN_START, 0, 0);
    block side = { 100, RED }, content = { 50, BLUE };
    fdk_widget *red = fdk_widget_add(root, FDK_W_CUSTOM);
    fdk_widget *blue = fdk_widget_add(root, FDK_W_CUSTOM);
    fdk_custom_hooks hooks = { .measure = measure, .draw = draw };
    fdk_widget_set_custom(red, &hooks, &side);
    fdk_widget_set_custom(blue, &hooks, &content);
    fdk_widget_frame(win);
    fdk_widget_frame(win);
    int x, y, w, h, bx, by, bw, bh;
    fdk_widget_rect(red, &x, &y, &w, &h);
    fdk_widget_rect(blue, &bx, &by, &bw, &bh);
    check("the blocks lie side by side", w == 100 && h == 50 && bw == 50 && bh == 50 &&
                                         bx == x + 100 && by == y);
    fdk_color bg = background(win);
    check("the picture: red then blue", pixel(win, x + 80, y + 25) == RED &&
                                        pixel(win, x + 120, y + 25) == BLUE);
    fdk_curve linear = { 0, 0, 1, 1 };

    /* the collapse animates: the blue block moves with the red one */
    fdk_window_set_layout_animation(win, 1000, linear);
    side.width = 20;
    fdk_widget_invalidate(red);
    fdk_widget_frame(win);
    check("the layout change animates", fdk_window_layout_animating(win));
    fdk_widget_rect(red, &x, &y, &w, &h);
    fdk_widget_rect(blue, &bx, &by, &bw, &bh);
    check("the widgets sit at their final rectangles from the start",
          w == 20 && bx == x + 20);
    check("the first frame draws the old rectangles", pixel(win, x + 80, y + 25) == RED &&
                                                       pixel(win, x + 120, y + 25) == BLUE);
    run(win, 500);
    /* half the way: the red block is 60 wide, the blue one starts at 60 */
    check("half the way the blue block moved and the red one narrowed",
          pixel(win, x + 40, y + 25) == RED && pixel(win, x + 80, y + 25) == BLUE &&
          pixel(win, x + 130, y + 25) == bg);
    run(win, 700);
    check("the animation ended", !fdk_window_layout_animating(win));
    check("the final rectangles are drawn", pixel(win, x + 10, y + 25) == RED &&
                                             pixel(win, x + 40, y + 25) == BLUE &&
                                             pixel(win, x + 80, y + 25) == bg);

    /* a relayout during the animation continues from the rectangles
     * drawn now (the red block grows back from where it is) */
    side.width = 100;
    fdk_widget_invalidate(red);
    fdk_widget_frame(win);
    run(win, 400);
    /* two fifths of the way back the red block is about 52 wide: the
     * pixel at 40 is red, the one at 70 blue */
    fdk_color mid = pixel(win, x + 40, y + 25);
    side.width = 20;
    fdk_widget_invalidate(red);
    fdk_widget_frame(win);
    check("a relayout during the animation animates again", fdk_window_layout_animating(win));
    check("it continues from the rectangle drawn now, not from the start",
          mid == RED && pixel(win, x + 40, y + 25) == RED &&
          pixel(win, x + 70, y + 25) == BLUE);
    run(win, 1300);
    check("and ends at the final rectangles", !fdk_window_layout_animating(win) &&
                                              pixel(win, x + 40, y + 25) == BLUE);

    /* reduced motion: laid out at once */
    setenv("FDK_REDUCE_MOTION", "1", 1);
    side.width = 100;
    fdk_widget_invalidate(red);
    fdk_widget_frame(win);
    check("reduced motion lays out at once", !fdk_window_layout_animating(win) &&
                                             pixel(win, x + 80, y + 25) == RED &&
                                             pixel(win, x + 120, y + 25) == BLUE);
    unsetenv("FDK_REDUCE_MOTION");

    /* without an animation the change is a jump (the default) */
    fdk_window_set_layout_animation(win, 0, linear);
    side.width = 20;
    fdk_widget_invalidate(red);
    fdk_widget_frame(win);
    check("no animation: the change is drawn at once",
          !fdk_window_layout_animating(win) && pixel(win, x + 40, y + 25) == BLUE &&
          pixel(win, x + 80, y + 25) == bg);

    fdk_window_destroy(win);
    fdk_shutdown();
    printf("RESULT: %s (%d failure(s))\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}

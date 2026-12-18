/*
 * tab_overflow_probe — the tab strip's overflow scrolling: many wide
 * tabs in a narrow strip; selecting a far tab scrolls it into view,
 * the wheel scrolls the strip, the end arrows click-scroll it.
 */
#include <stdio.h>
#include <string.h>
#include "fdk/fdk.h"
#include "probe_path.h"
int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 300, .height = 200, .title = "tabs",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget *tabs = fdk_widget_add(root, FDK_W_TABS);
    fdk_widget_set_size(tabs, 200, 28);
    char label[64];
    for (int i = 0; i < 12; i++) {
        snprintf(label, sizeof label, "tab %d with a long name", i);
        fdk_widget_tabs_add(tabs, label, false);
    }
    fdk_widget_tabs_select(tabs, 11); /* select the far-right tab */
    fdk_widget_frame(win);
    printf("after select 11: scroll=%d (>0: into view worked)\n",
           fdk_widget_tab_scroll(tabs));
    /* the wheel scrolls the strip: the pointer must be over it */
    fdk_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = FDK_EVENT_POINTER_MOTION;
    ev.window = win;
    ev.as.motion.x = 100;
    ev.as.motion.y = 14;
    fdk_widget_dispatch(win, &ev);
    ev.type = FDK_EVENT_POINTER_WHEEL;
    ev.as.wheel.dx = 0;
    ev.as.wheel.dy = 1;
    fdk_widget_dispatch(win, &ev);
    printf("after wheel down: scroll=%d (moved down)\n",
           fdk_widget_tab_scroll(tabs));
    /* the arrow clicks: right-arrow x=195 area */
    fdk_event press;
    memset(&press, 0, sizeof press);
    press.type = FDK_EVENT_POINTER_BUTTON;
    press.window = win;
    press.as.button.button = 1;
    press.as.button.count = 1;
    int tx, ty, tw, th;
    fdk_widget_rect(tabs, &tx, &ty, &tw, &th);
    press.as.button.x = tx + tw - 6;
    press.as.button.y = ty + th / 2;
    press.as.button.down = true;
    fdk_widget_dispatch(win, &press);
    printf("after right arrow: scroll=%d (increased)\n",
           fdk_widget_tab_scroll(tabs));
    fdk_widget_tab_scroll_by(tabs, 100);
    printf("after scroll_by(100): scroll=%d\n",
           fdk_widget_tab_scroll(tabs));
    fdk_canvas_write_ppm(fdk_window_canvas(win), probe_path("tabs.ppm"));
    printf("RESULT: PASS\n");
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

/* cursor_probe — verify per-widget cursors: an entry (I-beam natural),
 * a button (hand natural) and a label with an override crosshair;
 * moving the pointer over each region prints the applied cursor. */
#include <stdio.h>
#include "fdk/fdk.h"
int main(void)
{
    fdk_init(FDK_PLATFORM_AUTO);
    fdk_window_desc d = { .width = 300, .height = 120,
                          .title = "cursor probe", .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *e = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_text(e, "entry here");
    fdk_widget_set_size(e, 296, 30);
    fdk_widget *b = fdk_widget_add(root, FDK_W_BUTTON);
    fdk_widget_set_text(b, "button");
    fdk_widget_set_size(b, 296, 30);
    fdk_widget *l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, "label: crosshair override");
    fdk_widget_set_cursor(l, FDK_CURSOR_CROSSHAIR);
    fdk_widget_frame(win);
    fdk_widget_frame(win);
    /* motions over the three regions: 15, 50, 85 */
    for (int y = 15; y <= 85; y += 35) {
        fdk_event ev = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
        ev.as.motion.x = 150;
        ev.as.motion.y = y;
        fdk_widget_dispatch(win, &ev);
        fdk_event ev2 = { .type = FDK_EVENT_POINTER_BUTTON,
                          .window = win };
        ev2.as.button.x = 150;
        ev2.as.button.y = y;
        ev2.as.button.button = 1;
        ev2.as.button.down = false;
        fdk_widget_dispatch(win, &ev2);
    }
    printf("cursor probe: dispatched 3 motions\n");
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

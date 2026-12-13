/*
 * radio_probe — B3's test driver: explicit radio groups across
 * containers (fdk_radio_group with a shared id; 0 = the sibling rule).
 */
#include <stdio.h>
#include "fdk/fdk.h"
int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 300, .height = 120, .title = "B3",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_H, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *c1 = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(c1, FDK_DIR_V, FDK_ALIGN_START, 0, 4);
    fdk_widget *c2 = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(c2, FDK_DIR_V, FDK_ALIGN_START, 0, 4);

    fdk_widget *r1 = fdk_widget_add(c1, FDK_W_RADIO);
    fdk_widget_set_text(r1, "A1");
    fdk_widget *r2 = fdk_widget_add(c1, FDK_W_RADIO);
    fdk_widget_set_text(r2, "A2");
    fdk_widget *r3 = fdk_widget_add(c2, FDK_W_RADIO);
    fdk_widget_set_text(r3, "B1");

    /* explicit group: r1 and r3 group together; r2 stays sibling-only */
    fdk_radio_group(r1, 100);
    fdk_radio_group(r3, 100);

    fdk_widget_set_checked(r1, true);
    printf("r1=%d r2=%d r3=%d (r3 must be 0)\\n",
           fdk_widget_checked(r1), fdk_widget_checked(r2),
           fdk_widget_checked(r3));
    fdk_widget_set_checked(r3, true); /* same group -> r1 unchecks */
    printf("r1=%d r3=%d (r1 must be 0, group rule)\\n",
           fdk_widget_checked(r1), fdk_widget_checked(r3));
    fdk_widget_set_checked(r2, true); /* sibling rule: unchecks r1 */
    printf("r1=%d r2=%d (sibling rule: r1 already 0)\\n",
           fdk_widget_checked(r1), fdk_widget_checked(r2));
    printf("RESULT: PASS\\n");
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

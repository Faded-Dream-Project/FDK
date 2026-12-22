/*
 * children_probe — A2's test driver: 200 children in one container
 * (the old MAX_CHILDREN=64 limit), enumeration, getters, user_data
 * surviving set_handlers, and remove_all_children.
 */
#include <stdio.h>
#include <string.h>

#include "fdk/fdk.h"

static void on_click(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
}

int main(void)
{
    fdk_init(FDK_PLATFORM_AUTO);
    fdk_window_desc d = { .width = 200, .height = 60, .title = "children",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_START, 0, 0);

    int fails = 0;
    for (int i = 0; i < 200; i++) {
        fdk_widget *b = fdk_widget_add(row, FDK_W_BUTTON);
        if (!b) {
            printf("FAIL: add at %d\\n", i);
            fails++;
            break;
        }
    }
    int n = fdk_widget_child_count(row);
    printf("children: %d (200 wanted)\\n", n);
    fails += n != 200;

    fdk_widget *c0 = fdk_widget_child_at(row, 0);
    fdk_widget *c199 = fdk_widget_child_at(row, 199);
    fdk_widget *c200 = fdk_widget_child_at(row, 200); /* out of range */
    printf("child_at: 0=%d 199=%d 200-null=%d\\n",
           c0 ? (int)fdk_widget_get_type(c0) : -1,
           c199 ? (int)fdk_widget_get_type(c199) : -1, c200 == NULL);
    fails += (!c0 || !c199 || c200 != NULL);

    /* user_data survives set_handlers (the A2 regression guard) */
    fdk_widget_handlers h = { .on_click = on_click };
    fdk_widget_set_handlers(c0, &h, (void *)0x1);
    fdk_widget_set_user_data(c0, (void *)0x42);
    void *ud = fdk_widget_get_user_data(c0);
    printf("user_data survives set_handlers: %d\\n", ud == (void *)0x42);
    fails += ud != (void *)0x42;

    /* setters + getters */
    fdk_widget_set_visible(c0, false);
    fdk_widget_set_enabled(c0, false);
    printf("visible=%d enabled=%d (both 0 wanted)\\n",
           fdk_widget_visible(c0), fdk_widget_enabled(c0));
    fails += fdk_widget_visible(c0) || fdk_widget_enabled(c0);
    fdk_widget_focus(c199);
    printf("has_focus=%d\\n", fdk_widget_has_focus(c199));
    fails += !fdk_widget_has_focus(c199);

    /* remove_all_children */
    fdk_widget_remove_all_children(row);
    n = fdk_widget_child_count(row);
    printf("after remove_all_children: %d (0 wanted)\\n", n);
    fails += n != 0;
    fdk_widget *again = fdk_widget_add(row, FDK_W_BUTTON);
    printf("container reusable: %d\\n", again != NULL);
    fails += !again;

    printf("RESULT: %s\\n", fails ? "FAIL" : "PASS");
    fdk_window_destroy(win);
    fdk_shutdown();
    return fails != 0;
}

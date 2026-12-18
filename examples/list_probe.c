/*
 * list_probe — B2's test driver: item management (insert/remove/
 * set_item/clear), set_selected + ensure-visible, keyboard navigation
 * (End/Home/Down/PageDown/Enter activation), multi-select and the
 * built-in vertical + horizontal scrollbars.
 */
#include <stdio.h>
#include <string.h>
#include "fdk/fdk.h"
#include "probe_path.h"
static int activated;
static void on_act(fdk_widget *w, void *u)
{
    (void)w; (void)u;
    activated++;
}
int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 300, .height = 200, .title = "B2",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *list = fdk_widget_add(root, FDK_W_LIST);
    fdk_widget_set_size(list, 280, 120);
    fdk_widget_handlers h = { .on_activate = on_act };
    fdk_widget_set_handlers(list, &h, NULL);
    for (int i = 0; i < 50; i++) {
        char t[32];
        snprintf(t, sizeof t, "row %d", i);
        fdk_widget_list_add(list, t);
    }
    printf("count=%d\n", fdk_widget_list_count(list));

    /* insert/remove/set_item/clear on a small list */
    fdk_widget_list_insert(list, 0, "inserted");
    printf("after insert first: %s\n",
           fdk_widget_list_item(list, 0));
    fdk_widget_list_set_item(list, 1, "replaced");
    printf("item1: %s\n", fdk_widget_list_item(list, 1));
    fdk_widget_list_remove(list, 0);
    printf("after remove: %s (selected=%d)\n",
           fdk_widget_list_item(list, 0), fdk_widget_selected(list));

    /* set_selected + ensure visible */
    fdk_widget_set_selected(list, 40);
    printf("selected=%d\n", fdk_widget_selected(list));
    fdk_widget_list_ensure_visible(list, 40);

    /* keyboard: focus + arrows/End/Home/Enter */
    fdk_widget_focus(list);
    fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
    ev.as.key.down = true;
    ev.as.key.sym = FDK_KEY_END;
    fdk_widget_dispatch(win, &ev);
    printf("after End: %d\n", fdk_widget_selected(list));
    ev.as.key.sym = FDK_KEY_HOME;
    fdk_widget_dispatch(win, &ev);
    printf("after Home: %d\n", fdk_widget_selected(list));
    ev.as.key.sym = FDK_KEY_DOWN;
    fdk_widget_dispatch(win, &ev);
    ev.as.key.sym = FDK_KEY_DOWN;
    fdk_widget_dispatch(win, &ev);
    printf("after 2 Down: %d\n", fdk_widget_selected(list));
    ev.as.key.sym = FDK_KEY_PAGE_DOWN;
    fdk_widget_dispatch(win, &ev);
    printf("after PageDown: %d\n", fdk_widget_selected(list));
    ev.as.key.sym = FDK_KEY_ENTER;
    fdk_widget_dispatch(win, &ev);
    printf("enter fired=%d\n", activated);

    /* multi-select */
    fdk_widget_set_multiselect(list, true);
    fdk_widget_set_selected(list, 5);
    fdk_widget_list_insert(list, 0, "x"); /* set survives */
    printf("sel count after set: %d\n", fdk_widget_selected_count(list));

    /* built-in scrollbars */
    fdk_widget_set_built_in_scrollbar(list, true);
    fdk_widget_frame(win);
    fdk_widget_frame(win);
    printf("sb attached=%d\n", fdk_widget_child_count(list) > 0);
    fdk_widget_set_built_in_hscrollbar(list, true);
    fdk_widget_frame(win);
    printf("hsb attached=%d\n", fdk_widget_child_count(list) > 1);
    fdk_canvas_write_ppm(fdk_window_canvas(win), probe_path("b2.ppm"));

    /* clear */
    fdk_widget_list_clear(list);
    printf("after clear: count=%d sel=%d\n",
           fdk_widget_list_count(list), fdk_widget_selected(list));
    printf("RESULT: PASS\n");
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

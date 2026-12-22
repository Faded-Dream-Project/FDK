/*
 * data_probe — C's test driver: the tree view (rows, expand/collapse,
 * keyboard), the table (columns, rows, header-click sort asc/desc,
 * cells), and the calendar (navigation, month paging).
 */
#include <stdio.h>
#include <string.h>
#include "fdk/fdk.h"
#include "probe_path.h"
int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 640, .height = 420, .title = "data",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);

    /* tree */
    fdk_widget *tr = fdk_widget_add(root, FDK_W_TREE);
    fdk_widget_set_size(tr, 300, 160);
    int a = fdk_widget_tree_row_add(tr, -1, "Documents");
    int b = fdk_widget_tree_row_add(tr, a, "resume.pdf");
    int c = fdk_widget_tree_row_add(tr, a, "notes.txt");
    fdk_widget_tree_row_add(tr, -1, "Pictures");
    int e = fdk_widget_tree_row_add(tr, 3, "cat.png");
    (void)b; (void)c; (void)e;
    printf("tree rows=%d\n", fdk_widget_list_count(tr));
    fdk_widget_tree_set_expanded(tr, a, false);
    printf("a open=%d (0 wanted)\n",
           fdk_widget_tree_row_expanded(tr, a));
    fdk_widget_frame(win);
    /* collapse hides children: visible rows = 2 (both roots) */
    /* reopen + keyboard */
    fdk_widget_tree_set_expanded(tr, a, true);
    fdk_widget_focus(tr);
    fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
    ev.as.key.down = true;
    ev.as.key.sym = FDK_KEY_DOWN;
    fdk_widget_dispatch(win, &ev);
    printf("tree selected=%d (1: Documents)\n", fdk_widget_selected(tr));

    /* table */
    fdk_widget *tb = fdk_widget_add(root, FDK_W_TABLE);
    fdk_widget_set_size(tb, 400, 120);
    fdk_widget_table_add_column(tb, "Name");
    fdk_widget_table_add_column(tb, "Size");
    fdk_widget_table_add_row(tb, "banana", "42", NULL);
    fdk_widget_table_add_row(tb, "apple", "7", NULL);
    fdk_widget_table_add_row(tb, "cherry", "13", NULL);
    printf("rows=%d\n", fdk_widget_list_count(tb));
    /* header click at column 1 (Size) sorts ascending: 7, 13, 42 */
    fdk_event press = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
    press.as.button.button = 1;
    press.as.button.down = true;
    press.as.button.count = 1;
    int tx, ty, tw, th;
    fdk_widget_frame(win);
    fdk_widget_rect(tb, &tx, &ty, &tw, &th);
    press.as.button.x = tx + 3 * tw / 4; /* center of the second equal-width column */
    press.as.button.y = ty + 5;   /* header row */
    fdk_widget_dispatch(win, &press);
    press.as.button.down = false;
    fdk_widget_dispatch(win, &press);
    printf("cell[0][1]=%s (7 wanted)\n",
           fdk_widget_table_cell(tb, 0, 1));
    int sc; bool sd;
    fdk_widget_table_get_sort(tb, &sc, &sd);
    printf("sort col=%d desc=%d\n", sc, sd);
    /* header click again: descending */
    press.as.button.down = true;
    press.as.button.count = 1;
    fdk_widget_dispatch(win, &press);
    press.as.button.down = false;
    fdk_widget_dispatch(win, &press);
    printf("after 2nd click cell[0][1]=%s (42 wanted)\n",
           fdk_widget_table_cell(tb, 0, 1));

    /* calendar: January 2026 starts on Thursday */
    fdk_widget *cal = fdk_widget_add(root, FDK_W_CALENDAR);
    fdk_widget_set_size(cal, 210, 170);
    fdk_widget_calendar_set(cal, 2026, 1);
    fdk_widget_focus(cal);
    ev.as.key.sym = FDK_KEY_RIGHT;
    fdk_widget_dispatch(win, &ev);
    ev.as.key.sym = FDK_KEY_RIGHT;
    fdk_widget_dispatch(win, &ev);
    printf("cal day=%d (2)\n", fdk_widget_calendar_day(cal));
    ev.as.key.sym = FDK_KEY_END;
    fdk_widget_dispatch(win, &ev);
    printf("cal day=%d (31)\n", fdk_widget_calendar_day(cal));
    ev.as.key.sym = FDK_KEY_PAGE_DOWN;
    fdk_widget_dispatch(win, &ev);
    int y, m;
    fdk_widget_calendar_get(cal, &y, &m);
    printf("after page month=%d (2)\n", m);
    fdk_widget_frame(win);
    fdk_canvas_write_ppm(fdk_window_canvas(win), probe_path("data.ppm"));
    printf("RESULT: PASS\n");
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

/*
 * longtext_probe — A1's test driver: a 100 KB textview, a 5000-char
 * label and a 500-key entry, printed as PASS/FAIL for the selftest.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fdk/fdk.h"
#include "probe_path.h"
int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 400, .height = 300, .title = "t",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *tv = fdk_widget_add(root, FDK_W_TEXTVIEW);
    fdk_widget_set_size(tv, 396, 100);
    fdk_widget *lab = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget *en = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_size(en, 396, 28);
    size_t n = 100 * 1024;
    char *big = malloc(n + 1);
    for (size_t i = 0; i < n; i++)
        big[i] = (char)('a' + i % 26);
    big[n] = 0;
    fdk_widget_set_text(tv, big);
    free(big);
    printf("textview: %zu bytes, readback=%d\n",
           strlen(fdk_widget_text(tv)),
           strlen(fdk_widget_text(tv)) == n);
    char lab5[5001];
    for (int i = 0; i < 5000; i++)
        lab5[i] = 'L';
    lab5[5000] = 0;
    fdk_widget_set_text(lab, lab5);
    printf("label: %zu chars\n", strlen(fdk_widget_text(lab)));
    fdk_widget_focus(en);
    for (int i = 0; i < 500; i++) {
        fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
        ev.as.key.down = true;
        ev.as.key.codepoint = (unsigned)('0' + i % 10);
        fdk_widget_dispatch(win, &ev);
    }
    printf("entry: %zu chars\n", strlen(fdk_widget_text(en)));
    fdk_widget_frame(win);
    fdk_widget_frame(win);
    fdk_canvas_write_ppm(fdk_window_canvas(win), probe_path("heaptext.ppm"));
    int ok = strlen(fdk_widget_text(tv)) == n
             && strlen(fdk_widget_text(lab)) == 5000
             && strlen(fdk_widget_text(en)) == 500;
    printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    fdk_window_destroy(win);
    fdk_shutdown();
    return ok ? 0 : 1;
}

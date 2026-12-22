/*
 * dnd_peer — the cross-process half of the DnD pair: dnd_probe --own
 * holds the drag source (a provider on the clipboard); this process
 * owns the target window with a drop-target entry. The two-process
 * case catches atom and window-id mistakes the same-process run hides
 * (each side has its own atom table and clip window).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "fdk/fdk.h"

static char got_payload[256];
static bool got;

static void on_drop(fdk_widget *w, const char *mime,
                    const unsigned char *data, size_t len, int x, int y)
{
    (void)w; (void)x; (void)y;
    if (mime && strcmp(mime, "text/plain;charset=utf-8") == 0 && len < 256) {
        memcpy(got_payload, data, len);
        got_payload[len] = '\0';
        got = true;
    }
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 300, .height = 200, .title = "dnd-dst",
                          .csd = FDK_CSD_OFF };
    fdk_window *dst = fdk_window_create(&d);
    if (!dst)
        return 1;
    fdk_window_set_position(dst, 340, 20);

    fdk_widget *root = fdk_widget_create(dst);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *entry = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_size(entry, 290, 30);
    fdk_widget_set_text(entry, "drop here");
    const char *mimes[] = { "text/plain;charset=utf-8" };
    fdk_widget_set_drop_mimes(entry, mimes, 1, on_drop, NULL);
    fdk_widget_frame(dst);

    printf("peer up\n");
    fflush(stdout);
    for (int i = 0; i < 800 && !got; i++) {
        fdk_event ev;
        fdk_wait_event(&ev, 50);
    }
    printf("%s: %s\n", got ? "delivered" : "NOT delivered", got_payload);
    printf("RESULT: %s\n", got ? "PASS" : "FAIL");
    fdk_window_destroy(dst);
    fdk_shutdown();
    return got ? 0 : 1;
}

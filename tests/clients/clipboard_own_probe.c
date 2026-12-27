/*
 * B9 clipboard ownership E2E (X11). Two instances: "hold" takes the
 * clipboard and reports the takeover; "steal" takes it over and
 * serves TARGETS and text through its own pump, so the holder's
 * enumeration is a real cross-process round trip.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>

static size_t provider(const char *mime, void *user, unsigned char **out)
{
    (void)user;
    static char payload[64];
    const char *who = NULL;
    /* the two sides answer with their own marker */
    if (!strcmp(mime, "text/plain") || !strcmp(mime, "UTF8_STRING"))
        who = "holder text";
    if (!strcmp(mime, "x-fdk/hold"))
        who = "holder bytes";
    if (!strcmp(mime, "x-fdk/steal"))
        who = "steal bytes";
    if (!who)
        return 0;
    snprintf(payload, sizeof payload, "%s", who);
    *out = (unsigned char *)payload;
    return strlen(payload);
}

int main(int argc, char **argv)
{
    if (argc != 2 || fdk_init(FDK_PLATFORM_X11) != 0)
        return 2;
    const char *mode = argv[1];
    fdk_window_desc d = { .width = 90, .height = 50, .title = "clip own" };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return 2;

    const char *mimes[2] = { "text/plain", strcmp(mode, "steal") == 0
                                        ? "x-fdk/steal" : "x-fdk/hold" };
    if (fdk_clipboard_set_formats(mimes, 2, provider, NULL) != 0) {
        printf("set_formats FAILED\n");
        return 1;
    }
    if (strcmp(mode, "steal") == 0) {
        printf("stealing\n");
        fflush(stdout);
        /* stay alive answering the holder's TARGETS request */
        fdk_event ev;
        uint64_t until = fdk_time_ms() + 3000;
        for (;;) {
            int64_t left = (int64_t)(until - fdk_time_ms());
            if (left <= 0)
                break;
            if (fdk_wait_event(&ev, (int)left)
                && ev.type == FDK_EVENT_WINDOW_CLOSE)
                break;
        }
    } else {
        printf("holding\n");
        fflush(stdout);
        fdk_event ev;
        for (;;) {
            if (!fdk_wait_event(&ev, -1))
                continue;
            if (ev.type == FDK_EVENT_CLIPBOARD_LOST) {
                printf("clipboard-lost\n");
                fflush(stdout);
                char list[512];
                int n = fdk_clipboard_formats(list, sizeof list, 3000);
                if (n < 0) {
                    printf("formats FAILED: %s\n", fdk_last_error());
                    fdk_window_destroy(win);
                    fdk_shutdown();
                    return 1;
                }
                printf("formats:");
                for (const char *p = list; *p; p += strlen(p) + 1)
                    printf(" %s", p);
                printf("\n");
                fflush(stdout);
                break;
            }
        }
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

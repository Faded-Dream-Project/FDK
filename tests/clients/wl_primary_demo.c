/*
 * B9 primary-selection E2E, Wayland side. The client sets BOTH
 * selections with its own texts, the mock takes both over, and the
 * reads must return the mock's two DIFFERENT texts — proving the
 * primary and the regular clipboard stay independent end to end.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>
#include <string.h>

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 100, .height = 60,
                          .title = "wlprimary" };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return 1;

    /* both selections get the client's own (distinct) texts */
    if (fdk_clipboard_set_text("client clip text") != 0) {
        printf("clip set FAILED\n");
        return 1;
    }
    if (fdk_primary_set_text("client primary text") != 0) {
        printf("primary set FAILED\n");
        return 1;
    }
    /* the own-text shortcut answers immediately, before the mock's
     * takeover can even arrive */
    char own[128];
    if (fdk_primary_get_text(own, sizeof own, 100) <= 0
        || strcmp(own, "client primary text") != 0) {
        printf("own-shortcut WRONG: '%s'\n", own);
        return 1;
    }
    printf("own: %s\n", own);
    fflush(stdout);

    /* let the mock's takeovers land (the clipboard one arrives as
     * FDK_EVENT_CLIPBOARD_LOST, which also drives the pump) */
    fdk_event ev;
    int lost = 0;
    for (int i = 0; i < 8 && !lost; i++)
        if (fdk_wait_event(&ev, 300) && ev.type == FDK_EVENT_CLIPBOARD_LOST)
            lost = 1;
    printf("clipboard-lost %d\n", lost);
    fflush(stdout);
    /* the primary takeover carries no FDK event of its own — it
     * arrives as the source's cancelled + the device's selection,
     * which only dispatch during a pump; the loop above may have
     * stopped at the clipboard's event with these still pending */
    for (int i = 0; i < 4; i++)
        fdk_wait_event(&ev, 150);

    /* now the reads: each must go through the mock's own offer and
     * return ITS text for THAT selection — neither the client's own
     * texts nor the other selection's content */
    int failures = 0;
    char clip[256], prim[256];
    if (fdk_clipboard_get_text(clip, sizeof clip, 3000) <= 0) {
        printf("clip get FAILED: %s\n", fdk_last_error());
        failures++;
    } else if (strcmp(clip, "from the mock compositor") != 0) {
        printf("clip WRONG: '%s'\n", clip);
        failures++;
    } else {
        printf("clip: %s\n", clip);
    }
    int n = fdk_primary_get_text(prim, sizeof prim, 3000);
    if (n < 0) {
        printf("primary get FAILED: %s\n", fdk_last_error());
        failures++;
    } else if (n == 0) {
        printf("primary get EMPTY\n");
        failures++;
    } else if (strcmp(prim, "mock primary text") != 0) {
        printf("primary WRONG: '%s'\n", prim);
        failures++;
    } else {
        printf("primary: %s\n", prim);
    }
    /* the independence itself: the two live texts differ and each
     * kept its own mock payload */
    if (strcmp(clip, prim) == 0) {
        printf("independence WRONG: both read '%s'\n", clip);
        failures++;
    }
    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");

    fdk_window_destroy(win);
    fdk_shutdown();
    return failures ? 1 : 0;
}

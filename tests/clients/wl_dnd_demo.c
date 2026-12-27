/*
 * wl_dnd_demo — the Wayland DnD target side against the mock: a
 * window with an entry (a text drop target) receives the mock's drag
 * offer (data_offer with text/plain;charset=utf-8); the mock sends
 * the button release of the drag; the client reads the offer through
 * the pipe and delivers 'from the mock compositor' to the entry.
 */
#include <stdio.h>
#include <string.h>

#include "fdk/fdk.h"

static size_t drag_payload(const char *mime, void *user,
                           unsigned char **out)
{
    (void)user;
    if (strcmp(mime, "text/plain;charset=utf-8") != 0)
        return 0;
    *out = (unsigned char *)"drag-out payload";
    return 18;
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 300, .height = 120, .title = "wl-dnd",
                          .app_id = "org.fadeddream.fdk.wldnd" };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *entry = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_size(entry, 290, 30);
    fdk_widget_set_text(entry, "drop here");
    fdk_widget_frame(win);

    printf("wl dnd demo up\n");
    fflush(stdout);

    /* the mock drives three phases (B9): a negotiated MOVE drop over
     * the entry, a rejected drop over empty space, and a cancelled
     * drag — each must leave exactly the right thing behind */
    bool ok = true;
    /* phase 1: the drop delivers with the negotiated action */
    for (int i = 0; i < 200; i++) {
        fdk_event ev;
        fdk_wait_event(&ev, 30);
        if (strcmp(fdk_widget_text(entry), "from the mock compositor")
            == 0)
            break;
    }
    const char *got = fdk_widget_text(entry);
    unsigned action = fdk_drag_last_action();
    printf("entry text: '%s'\n", got);
    printf("action: %s\n", action == FDK_DND_MOVE ? "move"
                              : action == FDK_DND_COPY ? "copy"
                              : action == FDK_DND_LINK ? "link"
                                                       : "none");
    ok &= strcmp(got, "from the mock compositor") == 0;
    ok &= action == FDK_DND_MOVE;

    /* phase 2: a drop where nothing accepts — no delivery at all */
    for (int i = 0; i < 30; i++) {
        fdk_event ev;
        fdk_wait_event(&ev, 30);
    }
    ok &= strcmp(fdk_widget_text(entry), "from the mock compositor")
          == 0;
    printf("reject: %s\n",
           strcmp(fdk_widget_text(entry), "from the mock compositor")
                       == 0 ? "no drop" : "WRONG: delivered anyway");

    /* phase 3: the drag is cancelled mid-air — still no delivery */
    for (int i = 0; i < 30; i++) {
        fdk_event ev;
        fdk_wait_event(&ev, 30);
    }
    ok &= strcmp(fdk_widget_text(entry), "from the mock compositor")
          == 0;
    printf("cancel: %s\n",
           strcmp(fdk_widget_text(entry), "from the mock compositor")
                       == 0 ? "no drop" : "WRONG: delivered anyway");

    /* phase 4: the mock drives a drag OUT of the entry — the drag
     * must carry the preview image as its icon surface, and end when
     * the compositor cancels it */
    {
        static uint32_t pixels[24 * 24];
        for (int i = 0; i < 24 * 24; i++)
            pixels[i] = 0x8060c0ffu;
        fdk_image img = { .w = 24, .h = 24, .pixels = pixels };
        if (fdk_drag_set_preview(&img) != 0)
            ok = false;
        /* the drag arm needs a selected range in the entry */
        fdk_widget_entry_select(entry, 0, -1);
        const char *dm[] = { "text/plain;charset=utf-8" };
        fdk_widget_set_drag_source(entry, dm, 1, drag_payload, NULL);
        bool ended = false;
        for (int i = 0; i < 60 && !ended; i++) {
            fdk_event ev;
            if (!fdk_wait_event(&ev, 50))
                continue;
            if (ev.type == FDK_EVENT_DRAG_END)
                ended = true;
            /* the press + motion must reach the widget layer for the
             * drag-source gesture to arm and fire */
            fdk_widget_dispatch(win, &ev);
        }
        printf("drag-out: %s\n", ended ? "ended" : "NEVER ENDED");
        ok &= ended;
    }

    printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    fdk_window_destroy(win);
    fdk_shutdown();
    return ok ? 0 : 1;
}

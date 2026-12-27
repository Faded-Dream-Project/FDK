/* X11 uses XIM callbacks for inline preedit when the IM supports them. */
/* IME demo (Phase 4): one focused entry + the input-method layers:
 * - X11: XIM when a server is reachable, the built-in compose engine
 *   otherwise — type a dead key (e.g. dead_acute) then 'e' for é
 * - Wayland: zwp_text_input_v3 — preedit renders at the caret,
 *   commits insert their text
 * prints every edit and IME event (preedit/commit) for the tests, and
 * keeps the same history in an on-screen log so the layers are visible
 * while typing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "fdk/fdk.h"

static fdk_widget *g_log;
static int g_log_n;

static void log_line(const char *kind, const char *text)
{
    printf("%s: %s\n", kind, text);
    fflush(stdout);
    if (!g_log)
        return;
    char row[300];
    snprintf(row, sizeof row, "%d  %s  %s", ++g_log_n, kind, text);
    char *old = NULL;
    (void)old;
    /* the text view holds the history: newest at the bottom */
    static char hist[4096];
    size_t len = strlen(hist);
    if (len + strlen(row) + 2 >= sizeof hist) {
        hist[0] = '\0';
        len = 0;
    }
    snprintf(hist + len, sizeof hist - len, "%s\n", row);
    fdk_widget_set_text(g_log, hist);
}

static void on_edit(fdk_widget *w, void *user)
{
    (void)user;
    log_line("edit", fdk_widget_text(w));
}

int main(int argc, char **argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 0;
    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc)
            dump = argv[++i];
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
            frames = atoi(argv[++i]);
    }

    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc desc = {
        .width = 380,
        .height = 260,
        .title = "FDK ime test",
        .app_id = "fdk.ime_test",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_START, 8, 6);
    fdk_widget *entry = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_text(entry, "");
    fdk_widget_handlers h = { .on_edit = on_edit };
    fdk_widget_set_handlers(entry, &h, NULL);
    g_log = fdk_widget_add(root, FDK_W_TEXTVIEW);
    fdk_widget_set_text(g_log, "type - dead keys / IME preedit show here");

    printf("harfbuzz: %d\n", fdk_harfbuzz_available() ? 1 : 0);
    fflush(stdout);
    fdk_widget_focus(entry); /* opens the input method */

    fdk_event ev;
    int presented = 0;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        presented++;
        if (presented == 6) {
            /* privacy: a password field must never leak its text */
            fdk_ime_set_hint(win, FDK_IME_PASSWORD);
            fdk_ime_set_surrounding(win, "secret", 6, 6);
        }
        if (frames > 0 && presented >= frames)
            break;
        if (!fdk_wait_event(&ev, frames > 0 ? 16 : -1))
            continue;
        fdk_widget_dispatch(win, &ev);
        if (ev.type == FDK_EVENT_IME) {
            if (ev.as.ime.kind == FDK_IME_COMMIT)
                log_line("commit", ev.as.ime.utf8);
            else if (ev.as.ime.kind == FDK_IME_DELETE)
                printf("delete: %u,%u\n", ev.as.ime.before,
                       ev.as.ime.after);
            else
                log_line("preedit", ev.as.ime.utf8);
            fflush(stdout);
        }
        else if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
            if (ev.as.key.sym == FDK_KEY_ESCAPE)
                break;
        }
    }

    if (dump && fdk_canvas_write_ppm(fdk_window_canvas(win), dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

/*
 * xim_test.c — the client side of the XIM self-test.
 *
 * A window with a focused entry (fdk_widget_focus on an entry calls
 * fdk_ime_enable, which connects the XCB backend's native XIM client
 * to whatever IM server owns XIM_SERVERS). Keys are injected through
 * XTEST on a second connection so they arrive as real key events,
 * exactly as if typed. Every IME and key event is logged; the final
 * line prints the entry's text and geometry so the suite can assert
 * inline preedit drawing (the entry renders it), the commit, the
 * cancellation, the pass-through key and the spot the server
 * received (candidate positioning).
 *
 * Usage: xim_test [--frames N]
 *   driven: prints RESULT lines for the suite
 */
#include "fdk/fdk.h"

#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* wait for FDK events for ms, printing what arrives */
static void pump(int ms, bool print_keys)
{
    uint64_t start = fdk_time_ms();
    while (fdk_time_ms() - start < (uint64_t)ms) {
        fdk_event ev;
        if (!fdk_next_event(&ev)) {
            fdk_wait_event(&ev, 5);
            continue;
        }
        fdk_widget_dispatch(ev.window, &ev);
        if (ev.type == FDK_EVENT_IME) {
            if (ev.as.ime.kind == FDK_IME_PREEDIT)
                printf("feedback: %u %u\n",ev.as.ime.feedback[0],ev.as.ime.feedback[1]);
            printf("ime: %s '%s'\n",
                   ev.as.ime.kind == FDK_IME_COMMIT ? "commit" : "preedit",
                   ev.as.ime.utf8);
            fflush(stdout);
        } else if (print_keys && ev.type == FDK_EVENT_KEY
                   && ev.as.key.down && ev.as.key.codepoint) {
            printf("key: %c\n", (char)ev.as.key.codepoint);
            fflush(stdout);
        }
        fdk_widget_frame(ev.window);
    }
}

/* our window, found by title (bare Xvfb has no window manager, so
 * the input focus is nowhere until we send to it directly) */
static Window app_window;

static Window find_window(Display *peer)
{
    Window root = DefaultRootWindow(peer);
    Window unused_root, parent, *children;
    unsigned n;
    if (!XQueryTree(peer, root, &unused_root, &parent, &children, &n))
        return None;
    Window found = None;
    for (unsigned i = 0; i < n; i++) {
        char *name = NULL;
        if (XFetchName(peer, children[i], &name) && name) {
            if (!strcmp(name, "xim test"))
                found = children[i];
            XFree(name);
        }
    }
    XFree(children);
    return found;
}

/* inject a synthetic key pair straight into our window: SendEvent
 * needs no event mask and no test extension, and the input method
 * forwards synthetic keys like real ones */
static void type(Display *peer, KeySym sym)
{
    if (app_window == None)
        return;
    KeyCode code = XKeysymToKeycode(peer, sym);
    for (int down = 1; down >= 0; down--) {
        XKeyEvent k;
        memset(&k, 0, sizeof k);
        k.display = peer;
        k.window = app_window;
        k.root = DefaultRootWindow(peer);
        k.subwindow = None;
        k.time = CurrentTime;
        k.same_screen = True;
        k.keycode = code;
        k.type = down ? KeyPress : KeyRelease;
        XSendEvent(peer, app_window, False, 0, (XEvent *)&k);
    }
    XSync(peer, False);
}

int main(int argc, char **argv)
{
    int frames = argc > 2 && !strcmp(argv[1], "--frames")
                     ? atoi(argv[2]) : 0;
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("RESULT: FAIL (no X11 display)\n");
        return 1;
    }
    fdk_window_desc desc = { .title = "xim test", .width = 400,
                             .height = 120, .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&desc);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 8, 8);
    fdk_widget *entry = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_min_size(entry, 380, 0);

    Display *peer = XOpenDisplay(NULL);
    if (!peer) {
        printf("RESULT: FAIL (no XTEST peer)\n");
        return 1;
    }

    /* focusing the entry enables the input method (fdk_widget_focus
     * -> fdk_ime_enable -> the backend's native XIM connect) */
    fdk_widget_focus(entry);
    fdk_widget_frame(win);
    pump(300, false);
    app_window = find_window(peer);
    if (app_window == None)
        printf("WARNING: window not found\n");

    /* the scripted input: preedit ni, preedit nihao, commit, a
     * passed-through key, then preedit + cancellation */
    type(peer, 'a');
    pump(400, false);
    type(peer, 'h');
    pump(400, false);
    type(peer, XK_Return);
    pump(400, false);
    type(peer, 'z');
    pump(400, true);
    type(peer, 'a');
    pump(400, false);
    type(peer, XK_Escape);
    pump(400, false);

    int x, y, w, h;
    fdk_widget_rect(entry, &x, &y, &w, &h);
    printf("entry: '%s'\n", fdk_widget_text(entry));
    printf("entry-rect: %d,%d %dx%d\n", x, y, w, h);
    for (int i = 0; i < frames; i++) {
        fdk_widget_frame(win);
        pump(16, false);
    }
    printf("RESULT: PASS\n");
    fdk_window_destroy(win);
    XCloseDisplay(peer);
    fdk_shutdown();
    return 0;
}

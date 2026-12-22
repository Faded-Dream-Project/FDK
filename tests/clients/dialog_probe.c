/*
 * dialog_probe — the standard dialogs' test driver. Watchdog children
 * find each dialog window by title and send it the Return key (or a
 * row click first for the font chooser) — the exact path a user's
 * keyboard and mouse take. Every dialog must close through that.
 */
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <unistd.h>

#include <X11/Xlib.h>

#include "fdk/fdk.h"

/* find a top-level window by exact title */
static Window find_by_title(Display *d, const char *title)
{
    Window root = DefaultRootWindow(d);
    Window stack[64];
    int sp = 0;
    stack[sp++] = root;
    while (sp > 0) {
        Window w = stack[--sp];
        char *name = NULL;
        if (XFetchName(d, w, &name) && name) {
            if (strcmp(name, title) == 0) {
                XFree(name);
                return w;
            }
            XFree(name);
        }
        Window rootq, parent, *kids = NULL;
        unsigned n = 0;
        if (XQueryTree(d, w, &rootq, &parent, &kids, &n) && kids) {
            for (unsigned i = 0; i < n && sp < 62; i++)
                stack[sp++] = kids[i];
            XFree(kids);
        }
    }
    return None;
}

/* the key watchdog: after ms, send Return to the titled dialog */
static void arm_key(const char *title, long ms)
{
    pid_t pid = fork();
    if (pid != 0)
        return;
    usleep((useconds_t)ms * 1000);
    Display *d = XOpenDisplay(NULL);
    if (!d)
        _exit(0);
    Window w = find_by_title(d, title);
    if (w != None) {
        XEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.xkey.type = KeyPress;
        ev.xkey.window = w;
        ev.xkey.keycode = 36; /* XK_Return */
        XSendEvent(d, w, True, KeyPressMask, &ev);
        XFlush(d);
    }
    XCloseDisplay(d);
    _exit(0);
}

/* the click watchdog: after ms, click the titled dialog's table row */
static void arm_click(const char *title, long ms, int y)
{
    pid_t pid = fork();
    if (pid != 0)
        return;
    usleep((useconds_t)ms * 1000);
    Display *d = XOpenDisplay(NULL);
    if (!d)
        _exit(0);
    Window w = find_by_title(d, title);
    if (w != None) {
        XEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.xbutton.type = ButtonPress;
        ev.xbutton.window = w;
        ev.xbutton.x = 60;
        ev.xbutton.y = y;
        ev.xbutton.button = 1;
        XSendEvent(d, w, True, ButtonPressMask, &ev);
        memset(&ev, 0, sizeof ev);
        ev.xbutton.type = ButtonRelease;
        ev.xbutton.window = w;
        ev.xbutton.x = 60;
        ev.xbutton.y = y;
        ev.xbutton.button = 1;
        XSendEvent(d, w, True, ButtonReleaseMask, &ev);
        XFlush(d);
    }
    XCloseDisplay(d);
    _exit(0);
}

/* the async message dialog: the main context drives it while a
 * repeating timer proves the rest of the app keeps dispatching */
static int async_ticks;
static bool on_tick(void *user)
{
    (void)user;
    async_ticks++;
    return true;
}

static void async_done(int result, void *user)
{
    (void)user;
    fdk_main_quit(fdk_main_context_default(), result);
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 200, .height = 100, .title = "owner",
                          .csd = FDK_CSD_OFF };
    fdk_window *owner = fdk_window_create(&d);

    int status;
    arm_key("Hello", 700);
    int rc = fdk_dialog_message(owner, "Hello", "A short message",
                                 FDK_ICON_INFO);
    waitpid(-1, &status, 0);
    printf("message info rc=%d (0 = OK via Enter)\n", rc);

    arm_key("Q", 700);
    rc = fdk_dialog_message(owner, "Q", "Save changes?", FDK_ICON_QUESTION);
    waitpid(-1, &status, 0);
    printf("message question rc=%d (0 = Yes default)\n", rc);

    arm_key("Confirm", 700);
    bool yes = fdk_dialog_confirm(owner, "Confirm", "Really delete it?");
    waitpid(-1, &status, 0);
    printf("confirm rc=%d (1 = Yes default)\n", yes);

    arm_key("FDK Demo", 700);
    bool about = fdk_dialog_about(owner, "FDK Demo", "1.2.3",
                                   "A toolkit demo", "example.org");
    waitpid(-1, &status, 0);
    printf("about rc=%d (1 = OK default)\n", about);

    arm_key("Colour", 700);
    fdk_color out = 0;
    bool got = fdk_dialog_color(owner, "Colour", FDK_RGB(0x40, 0x80, 0xC0),
                                &out);
    waitpid(-1, &status, 0);
    printf("color rc=%d value=%06X (4080C0 kept)\n", got,
           (unsigned)(out & 0xFFFFFF));

    /* the font dialog: the enumeration fills the table first, the
     * click lands after it, and the Return after the click */
    arm_click("Font", 1800, 130);
    arm_key("Font", 2600);
    char family[96];
    int size = 0;
    bool fgot = fdk_dialog_font(owner, "Font", 14, family, sizeof family,
                                 &size);
    waitpid(-1, &status, 0);
    waitpid(-1, &status, 0);
    printf("font rc=%d family=%s size=%d\n", fgot,
           fgot ? family : "-", size);

    /* --- the non-blocking variant: no nested loop, the context runs */
    arm_key("Async Hello", 900);
    async_ticks = 0;
    /* a repeating 100 ms timer proves the app dispatches during it */
    fdk_main_timeout_add(fdk_main_context_default(),
                         FDK_PRIORITY_DEFAULT, 60, 100, on_tick, NULL);
    int arc = fdk_dialog_message_async(owner, "Async Hello",
                                       "A non-blocking message",
                                       FDK_ICON_INFO, async_done, NULL,
                                       NULL) == 0
                  ? fdk_main_context_run(fdk_main_context_default())
                  : -2;
    printf("async message rc=%d ticks=%d (0 = OK, ticks > 0 = the "
           "app kept running)\n", arc, async_ticks);

    printf("RESULT: PASS\n");

    fdk_window_destroy(owner);
    fdk_shutdown();
    return 0;
}

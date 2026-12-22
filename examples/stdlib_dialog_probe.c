/*
 * dialog_probe — drives the Phase 7 file dialog for the tests: opens
 * the chooser over a directory, prints that it is up, and reports how
 * it ended (cancelled via the chrome's close box in the suite). The
 * helper drives the real chrome gestures.
 */
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <X11/Xlib.h>

#include <stdlib.h>

#include "fdk/fdk.h"

/* the watchdog: after 800 ms the child sends WM_DELETE_WINDOW to the
 * dialog window (found by title), so the suite can drive the modal
 * chooser without pointer gestures. The dialog closes through exactly
 * the path a real window manager close takes. */
static void arm_watchdog(void)
{
    pid_t pid = fork();
    if (pid != 0)
        return; /* the parent runs the dialog; the child closes it */
    usleep(800 * 1000);
    Display *d = XOpenDisplay(NULL);
    if (!d)
        _exit(0);
    Window root = DefaultRootWindow(d);
    Window found = None;
    /* walk the tree for a window named like the dialog */
    Window stack[64];
    int sp = 0;
    stack[sp++] = root;
    while (sp > 0 && found == None) {
        Window w = stack[--sp];
        char *name = NULL;
        if (XFetchName(d, w, &name) && name) {
            if (strcmp(name, "Open") == 0)
                found = w;
            XFree(name);
        }
        if (found != None)
            break;
        Window parent, *kids = NULL;
        unsigned n = 0;
        if (XQueryTree(d, w, &root, &parent, &kids, &n) && kids) {
            for (unsigned i = 0; i < n && sp < 62; i++)
                stack[sp++] = kids[i];
            XFree(kids);
        }
    }
    if (found != None) {
        Atom protocols = XInternAtom(d, "WM_PROTOCOLS", False);
        Atom del = XInternAtom(d, "WM_DELETE_WINDOW", False);
        XEvent ev = { 0 };
        ev.xclient.type = ClientMessage;
        ev.xclient.window = found;
        ev.xclient.message_type = protocols;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = (long)del;
        ev.xclient.data.l[1] = CurrentTime;
        XSendEvent(d, found, False, NoEventMask, &ev);
        XFlush(d);
    }
    XCloseDisplay(d);
    _exit(0);
}

/* the async mode: the chooser runs as a main-context source (the
 * watchdog closes it) and the path arrives through the callback */
static void on_async_path(char *path, void *user)
{
    (void)user;
    printf("async dialog: %s\n", path ? path : "cancelled");
    fflush(stdout);
    free(path);
    fdk_main_quit(fdk_main_context_default(), 0);
}

int main(int argc, char **argv)
{
    const char *dir = NULL;
    bool async = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dir") == 0 && i + 1 < argc)
            dir = argv[++i];
        else if (strcmp(argv[i], "--async") == 0)
            async = true;
    }
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_dialog_desc desc = {
        .title = "Open",
        .start_dir = dir,
    };
    if (async) {
        arm_watchdog();
        printf("dialog: opened\n");
        fflush(stdout);
        if (!fdk_dialog_open_file_async(NULL, &desc, on_async_path,
                                        NULL, NULL)) {
            fprintf(stderr, "fdk: %s\n", fdk_last_error());
            fdk_shutdown();
            return 1;
        }
        fdk_main_context_run(fdk_main_context_default());
        fdk_shutdown();
        return 0;
    }
    char out[1024];
    arm_watchdog();
    printf("dialog: opened\n");
    fflush(stdout);
    bool ok = fdk_dialog_open_file(NULL, &desc, out, sizeof(out));
    int status = 0;
    waitpid(-1, &status, 0); /* reap the watchdog */
    printf("dialog: %s\n", ok ? out : "cancelled");
    fflush(stdout);
    fdk_shutdown();
    return 0;
}

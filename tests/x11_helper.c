/*
 * FDK test helper — drives an X11 window from outside so the self-test can
 * exercise resize and the WM_DELETE_WINDOW close path (test-only tool).
 *
 * Usage: x11_helper <window-title> <new-width> <new-height>
 *
 * Finds the window by title, resizes it, then sends WM_DELETE_WINDOW.
 */
#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Window find_by_name(Display *dpy, Window root, const char *title)
{
    Window parent, *children = NULL;
    unsigned int nchildren = 0;
    Window found = None;

    if (XQueryTree(dpy, root, &root, &parent, &children, &nchildren) == 0)
        return None;
    for (unsigned int i = 0; i < nchildren; i++) {
        char *name = NULL;
        if (XFetchName(dpy, children[i], &name) && name) {
            if (strcmp(name, title) == 0) {
                found = children[i];
                XFree(name);
                break;
            }
            XFree(name);
        }
        found = find_by_name(dpy, children[i], title);
        if (found != None)
            break;
    }
    if (children)
        XFree(children);
    return found;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: %s <title> <new-width> <new-height>\n", argv[0]);
        return 2;
    }
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "x11_helper: cannot open display\n");
        return 1;
    }
    const char *title = argv[1];
    int nw = atoi(argv[2]);
    int nh = atoi(argv[3]);

    Window win = None;
    for (int tries = 0; tries < 50 && win == None; tries++) {
        win = find_by_name(dpy, DefaultRootWindow(dpy), title);
        if (win == None) {
            XSync(dpy, False);
            usleep(100 * 1000);
        }
    }
    if (win == None) {
        fprintf(stderr, "x11_helper: window \"%s\" not found\n", title);
        XCloseDisplay(dpy);
        return 1;
    }

    /* resize -> the client must handle ConfigureNotify + redraw */
    XResizeWindow(dpy, win, (unsigned)nw, (unsigned)nh);
    XSync(dpy, False);
    usleep(700 * 1000);

    /* WM_DELETE_WINDOW -> the client must treat it as a close request */
    Atom protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    Atom delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win;
    ev.xclient.message_type = protocols;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)delete;
    ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, win, False, NoEventMask, &ev);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return 0;
}

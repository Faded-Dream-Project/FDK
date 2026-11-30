/*
 * FDK test helper — injects synthetic pointer motion so the self-test
 * can drive the real X11 cursor path (test-only tool). Synthetic
 * MotionNotify events via XSendEvent reach the app exactly like real
 * ones: its event loop sets the hovered zone's cursor, which builds
 * the actual server cursor from the theme image.
 *
 * Usage: x11_cursor_helper <window-title> <x> <y> [<x> <y> ...]
 *
 * Finds the window by title, then sends one MotionNotify per point.
 */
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
    if (argc < 4 || (argc - 2) % 2 != 0) { /* title + point pairs */
        fprintf(stderr, "usage: %s <title> <x> <y> [x y ...]\n", argv[0]);
        return 2;
    }
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "cannot open display\n");
        return 1;
    }
    Window win = find_by_name(dpy, DefaultRootWindow(dpy), argv[1]);
    if (win == None) {
        fprintf(stderr, "window '%s' not found\n", argv[1]);
        XCloseDisplay(dpy);
        return 1;
    }
    for (int i = 2; i + 1 < argc; i += 2) {
        int x = atoi(argv[i]), y = atoi(argv[i + 1]);
        XEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = MotionNotify;
        ev.xmotion.type = MotionNotify;
        ev.xmotion.display = dpy;
        ev.xmotion.window = win;
        ev.xmotion.root = DefaultRootWindow(dpy);
        ev.xmotion.x = x;
        ev.xmotion.y = y;
        ev.xmotion.x_root = x;
        ev.xmotion.y_root = y;
        ev.xmotion.same_screen = True;
        ev.xmotion.is_hint = NotifyNormal;
        XSendEvent(dpy, win, False, PointerMotionMask, &ev);
        XSync(dpy, False);
        usleep(120 * 1000); /* let the app's event loop run per point */
    }
    XCloseDisplay(dpy);
    return 0;
}

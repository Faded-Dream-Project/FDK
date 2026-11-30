/*
 * FDK test helper — injects synthetic pointer motion (and optionally
 * a click per point) so the self-test can drive real X11 paths
 * (test-only tool). Synthetic events via XSendEvent reach the app
 * exactly like real ones: its event loop sets the hovered zone's
 * cursor (the real server cursor from the theme image) and dispatches
 * clicks into the widget tree.
 *
 * Usage: x11_cursor_helper <window-title> <x> <y> [<x> <y> ...]
 *        X11_CLICK=1 env: also click (press + release) each point
 *        X11_WHEEL=<n> env: also send n wheel-down notches per point
 *        X11_RESIZE=WxH env: after the points, resize the window
 *        (a synthetic ConfigureNotify; real WMs send real ones)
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
    int click = getenv("X11_CLICK") && getenv("X11_CLICK")[0] == '1';
    int wheel = 0;
    if (getenv("X11_WHEEL"))
        wheel = atoi(getenv("X11_WHEEL"));
    if (wheel < 0)
        wheel = 0;
    int rw = 0, rh = 0;
    if (getenv("X11_RESIZE")) {
        if (sscanf(getenv("X11_RESIZE"), "%dx%d", &rw, &rh) != 2)
            rw = rh = 0;
        if (rw < 50 || rw > 4000 || rh < 50 || rh > 4000)
            rw = rh = 0;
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
        for (int n = 0; n < wheel; n++) {
            XEvent wev;
            memset(&wev, 0, sizeof(wev));
            wev.type = ButtonPress;
            wev.xbutton.type = ButtonPress;
            wev.xbutton.display = dpy;
            wev.xbutton.window = win;
            wev.xbutton.root = DefaultRootWindow(dpy);
            wev.xbutton.button = 5; /* wheel down, press only */
            wev.xbutton.x = x;
            wev.xbutton.y = y;
            wev.xbutton.same_screen = True;
            XSendEvent(dpy, win, False, ButtonPressMask, &wev);
            XSync(dpy, False);
            usleep(120 * 1000);
        }
        if (click) {
            for (int st = ButtonPress; st <= ButtonRelease; st++) {
                XEvent bev;
                memset(&bev, 0, sizeof(bev));
                bev.type = st;
                bev.xbutton.type = st;
                bev.xbutton.display = dpy;
                bev.xbutton.window = win;
                bev.xbutton.root = DefaultRootWindow(dpy);
                bev.xbutton.button = Button1;
                bev.xbutton.x = x;
                bev.xbutton.y = y;
                bev.xbutton.x_root = x;
                bev.xbutton.y_root = y;
                bev.xbutton.same_screen = True;
                XSendEvent(dpy, win, False,
                           st == ButtonPress ? ButtonPressMask
                                              : ButtonReleaseMask,
                           &bev);
                XSync(dpy, False);
                usleep(120 * 1000);
            }
        }
    }
    if (rw > 0 && rh > 0) {
        XWindowAttributes wa;
        if (XGetWindowAttributes(dpy, win, &wa)) {
            XEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = ConfigureNotify;
            ev.xconfigure.type = ConfigureNotify;
            ev.xconfigure.display = dpy;
            ev.xconfigure.event = win;
            ev.xconfigure.window = win;
            ev.xconfigure.x = wa.x;
            ev.xconfigure.y = wa.y;
            ev.xconfigure.width = rw;
            ev.xconfigure.height = rh;
            ev.xconfigure.border_width = wa.border_width;
            ev.xconfigure.above = None;
            ev.xconfigure.override_redirect = False;
            XSendEvent(dpy, win, False, StructureNotifyMask, &ev);
            XSync(dpy, False);
            usleep(250 * 1000); /* let the app reflow + repaint */
        }
    }
    XCloseDisplay(dpy);
    return 0;
}

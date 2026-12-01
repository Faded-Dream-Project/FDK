/*
 * FDK test helper — drives an X11 window from outside so the self-test can
 * exercise resize and the WM_DELETE_WINDOW close path (test-only tool).
 *
 * Usage:
 *   x11_helper <window-title> <new-width> <new-height>
 *     resize, then send WM_DELETE_WINDOW
 *   x11_helper --keys <window-title> <keysym-name>...
 *     send KeyPress+KeyRelease for each keysym (by name, XStringToKeysym)
 *   x11_helper --resource "<resource line>" | "" [hold-seconds]
 *     set the root window's RESOURCE_MANAGER property (what xrdb does;
 *     an empty value removes it) — the platform's Xft.rgba hint — and
 *     stay connected for the hold time: an X server resets its
 *     properties when the last client goes, so the property only lives
 *     while this connection does
 */
#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdbool.h>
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
    if ((argc == 3 || argc == 4) && strcmp(argv[1], "--resource") == 0) {
        Display *dpy = XOpenDisplay(NULL);
        if (!dpy) {
            fprintf(stderr, "x11_helper: cannot open display\n");
            return 1;
        }
        Window root = DefaultRootWindow(dpy);
        if (argv[2][0])
            XChangeProperty(dpy, root, XA_RESOURCE_MANAGER, XA_STRING, 8,
                            PropModeReplace, (const unsigned char *)argv[2],
                            (int)strlen(argv[2]));
        else
            XDeleteProperty(dpy, root, XA_RESOURCE_MANAGER);
        XSync(dpy, False);
        if (argc == 4)
            sleep((unsigned)atoi(argv[3]));
        XCloseDisplay(dpy);
        return 0;
    }
    bool keys_mode = argc > 1 && strcmp(argv[1], "--keys") == 0;
    if (!keys_mode && argc != 4) {
        fprintf(stderr, "usage: %s <title> <new-width> <new-height>\n"
                        "       %s --keys <title> <keysym>...\n",
                argv[0], argv[0]);
        return 2;
    }
    if (keys_mode && argc < 4) {
        fprintf(stderr, "usage: %s --keys <title> <keysym>...\n", argv[0]);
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
        win = find_by_name(dpy, DefaultRootWindow(dpy),
                           keys_mode ? argv[2] : title);
        if (win == None) {
            XSync(dpy, False);
            usleep(100 * 1000);
        }
    }
    if (win == None) {
        fprintf(stderr, "x11_helper: window \"%s\" not found\n",
                keys_mode ? argv[2] : title);
        XCloseDisplay(dpy);
        return 1;
    }

    if (argc > 2 && strcmp(argv[1], "--keys") == 0) {
        /* key injection: the IME/compose paths process KeyPress
         * events through XIM or the built-in engine */
        for (int k = 3; k < argc; k++) {
            KeySym ks = XStringToKeysym(argv[k]);
            if (!ks || ks == NoSymbol) {
                fprintf(stderr, "x11_helper: unknown keysym %s\n", argv[k]);
                XCloseDisplay(dpy);
                return 1;
            }
            for (int press = 1; press >= 0; press--) {
                XEvent ev;
                memset(&ev, 0, sizeof(ev));
                ev.xkey.type = press ? KeyPress : KeyRelease;
                ev.xkey.window = win;
                ev.xkey.root = DefaultRootWindow(dpy);
                ev.xkey.subwindow = None;
                ev.xkey.time = CurrentTime;
                ev.xkey.x = 10;
                ev.xkey.y = 10;
                ev.xkey.x_root = 10;
                ev.xkey.y_root = 10;
                ev.xkey.state = 0;
                ev.xkey.keycode = XKeysymToKeycode(dpy, ks);
                ev.xkey.same_screen = True;
                if (ev.xkey.keycode == 0) {
                    /* a keysym with no keycode on this layout (dead
                     * keys on US): map it onto the last keycode for
                     * the life of the injection, then restore */
                    int min_kc = 0, max_kc = 0, per = 0;
                    XDisplayKeycodes(dpy, &min_kc, &max_kc);
                    int kc = max_kc;
                    int n_old = 0;
                    KeySym *old = XGetKeyboardMapping(dpy, kc, 1, &per);
                    XChangeKeyboardMapping(dpy, kc, 1, &ks, 1);
                    XSync(dpy, False);
                    ev.xkey.keycode = (unsigned)kc;
                    XSendEvent(dpy, win, False, NoEventMask, &ev);
                    XFlush(dpy);
                    usleep(80 * 1000);
                    if (old) {
                        XChangeKeyboardMapping(dpy, kc, per, old, 1);
                        XFree(old);
                    }
                    XFlush(dpy);
                    usleep(30 * 1000);
                    continue;
                }
                XSendEvent(dpy, win, False, NoEventMask, &ev);
                XFlush(dpy);
                usleep(80 * 1000);
            }
        }
        XCloseDisplay(dpy);
        return 0;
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

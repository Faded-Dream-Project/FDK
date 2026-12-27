/*
 * B9 clipboard-manager E2E (X11), two processes. "manager" is a
 * minimal freedesktop clipboard manager: it owns CLIPBOARD_MANAGER,
 * answers the SaveTargets handshake by reading the current owner's
 * targets and text, then takes the CLIPBOARD ownership itself.
 * "client" sets the clipboard through FDK and hands it over with
 * fdk_clipboard_offer_manager.
 */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include "../../include/fdk/fdk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;

    Display *d = XOpenDisplay(NULL);
    if (!d)
        return 2;
    Window w = XCreateSimpleWindow(d, DefaultRootWindow(d),
                                   0, 0, 10, 10, 0, 0, 0);
    Atom mgr = XInternAtom(d, "CLIPBOARD_MANAGER", False);
    Atom clip = XInternAtom(d, "CLIPBOARD", False);
    Atom save_targets = XInternAtom(d, "SAVE_TARGETS", False);
    Atom utf8 = XInternAtom(d, "UTF8_STRING", False);
    XSelectInput(d, w, 0);

    if (strcmp(argv[1], "manager") == 0) {
        /* own the manager selection */
        XSetSelectionOwner(d, mgr, w, CurrentTime);
        printf("manager ready\n");
        fflush(stdout);
        /* wait for SaveTargets messages, over and over */
        for (int handshake = 0; handshake < 8; handshake++)
        for (int i = 0; i < 200; i++) {
            XEvent ev;
            while (XPending(d)) {
                XNextEvent(d, &ev);
                if (ev.type == ClientMessage
                    && ev.xclient.message_type == mgr
                    && (Atom)ev.xclient.data.l[0] == save_targets) {
                    /* read the current owner's text the ordinary way */
                    XConvertSelection(d, clip, utf8, mgr, w, CurrentTime);
                    XSync(d, False);
                    for (int k = 0; k < 50; k++) {
                        XEvent se;
                        while (XPending(d)) {
                            XNextEvent(d, &se);
                            if (se.type == SelectionNotify
                                && se.xselection.property != None)
                                goto got;
                        }
                        usleep(20000);
                    }
                    break;
                got:;
                    Atom actual;
                    int fmt;
                    unsigned long n, left;
                    unsigned char *data = NULL;
                    XGetWindowProperty(d, w, mgr, 0, 1 << 16, True,
                                       AnyPropertyType, &actual, &fmt,
                                       &n, &left, &data);
                    printf("manager read: '%s'\n",
                           data ? (char *)data : "");
                    fflush(stdout);
                    /* take the clipboard ourselves: the client's
                     * SelectionClear is its handshake answer */
                    XSetSelectionOwner(d, clip, w, CurrentTime);
                    XSync(d, False);
                    printf("manager took the clipboard\n");
                    fflush(stdout);
                    /* stay alive for more handshakes: clients keep
                     * exiting and offering their clipboard */
                }
            }
            usleep(20000);
        }
        printf("manager saw no SaveTargets\n");
        XCloseDisplay(d);
        return 1;
    }

    fdk_window_desc dw = { .width = 40, .height = 30,
                          .title = "clipmgr" };
    if (strcmp(argv[1], "client-auto") == 0) {
        /* the automatic path: no explicit call, fdk_shutdown must
         * hand the clipboard over on its own */
        if (fdk_init(FDK_PLATFORM_X11) != 0 || fdk_window_create(&dw) == NULL) {
            printf("init failed\n");
            return 2;
        }
        if (fdk_clipboard_set_text("manager survives") != 0) {
            printf("set failed\n");
            return 1;
        }
        fdk_shutdown();
        XCloseDisplay(d);
        return 0;
    }

    /* client: set the clipboard through FDK, then hand it over */
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("init failed\n");
        return 2;
    }
    fdk_window *win = fdk_window_create(&dw);
    if (!win || fdk_clipboard_set_text("manager survives") != 0) {
        printf("set failed\n");
        return 1;
    }
    int rc = fdk_clipboard_offer_manager(3000);
    printf("offer_manager rc=%d\n", rc);
    fflush(stdout);
    fdk_window_destroy(win);
    fdk_shutdown();
    XCloseDisplay(d);
    return rc == 0 ? 0 : 1;
}

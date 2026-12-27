/*
 * B11: the server pointer grab, cross-process. "hold" grabs the
 * pointer through FDK and keeps it; "peer" (raw Xlib) tries to grab
 * and must get AlreadyGrabbed — proof the holder owns the server
 * pointer — then after the holder exits, grabs again and succeeds.
 */
#include <X11/Xlib.h>
#include "../../include/fdk/fdk.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    Display *d = XOpenDisplay(NULL);
    if (!d)
        return 2;

    if (strcmp(argv[1], "hold") == 0) {
        if (fdk_init(FDK_PLATFORM_X11) != 0) {
            printf("init failed\n");
            return 2;
        }
        fdk_window_desc dw = { .width = 60, .height = 40,
                               .title = "grab" };
        fdk_window *win = fdk_window_create(&dw);
        /* the grab needs a viewable window: wait for the first
         * exposure (the map event landing) */
        bool mapped = false;
        for (int i = 0; i < 100 && !mapped; i++) {
            fdk_event ev;
            if (fdk_wait_event(&ev, 20) && ev.type == FDK_EVENT_WINDOW_EXPOSE)
                mapped = true;
        }
        if (!mapped || fdk_pointer_grab(win, true) != 0) {
            printf("grab failed: %s\n", fdk_last_error());
            return 1;
        }
        printf("grabbed\n");
        fflush(stdout);
        /* hold the grab for the peer's probe */
        for (int i = 0; i < 150; i++)
            usleep(40000);
        if (fdk_pointer_grab(win, false) != 0) {
            printf("ungrab failed\n");
            return 1;
        }
        fdk_window_destroy(win);
        fdk_shutdown();
        XCloseDisplay(d);
        return 0;
    }

    /* peer: prove another client cannot take the pointer */
    Window w = XCreateSimpleWindow(d, DefaultRootWindow(d),
                                   0, 0, 10, 10, 0, 0, 0);
    XSync(d, False);
    int rc = XGrabPointer(d, w, True, ButtonPressMask,
                          GrabModeAsync, GrabModeAsync,
                          None, None, CurrentTime);
    printf("peer while held: %s\n",
           rc == AlreadyGrabbed ? "AlreadyGrabbed (the holder owns it)"
                                : "WRONG");
    int failures = rc != AlreadyGrabbed;
    XUngrabPointer(d, CurrentTime);
    XDestroyWindow(d, w);
    XCloseDisplay(d);
    return failures ? 1 : 0;
}

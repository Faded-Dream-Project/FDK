/* theme_dbg.c — verify fdk_system_theme_get picks the EWMH scheme.
 * With argv[1] == "set-dark"/"set-light" it also plants the root
 * _NET_WM_COLOR_SCHEME property first (the xprop replacement — the
 * sandbox has none). argv[2] names the expected outcome. */
#include <stdio.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include "fdk/fdk.h"

int main(int argc, char **argv)
{
    fdk_init(FDK_PLATFORM_X11);
    if (argc > 1
        && (strcmp(argv[1], "set-dark") == 0
            || strcmp(argv[1], "set-light") == 0)) {
        Display *d = XOpenDisplay(NULL);
        if (d) {
            Atom a = XInternAtom(d, "_NET_WM_COLOR_SCHEME", False);
            const char *v = strcmp(argv[1], "set-dark") == 0
                                ? "prefer-dark" : "prefer-light";
            XChangeProperty(d, DefaultRootWindow(d), a, XA_STRING, 8,
                             PropModeReplace, (unsigned char *)v,
                             (int)strlen(v));
            XCloseDisplay(d);
        }
    }
    fdk_system_theme t = fdk_system_theme_get();
    const char *want = argc > 2 ? argv[2] : "?";
    printf("theme: %d (0=unknown 1=light 2=dark) err=%s\n", t,
           t == FDK_THEME_UNKNOWN ? fdk_last_error() : "-");
    int bad = (strcmp(want, "dark") == 0 && t != FDK_THEME_DARK)
              || (strcmp(want, "light") == 0 && t != FDK_THEME_LIGHT)
              || (strcmp(want, "unknown") == 0 && t != FDK_THEME_UNKNOWN);
    printf("theme check: %s\n", bad ? "FAIL" : "PASS");
    fdk_shutdown();
    return bad;
}

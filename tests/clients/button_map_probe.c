/*
 * B11: the server button map. Reads the default, swaps the middle
 * and right buttons, verifies the server accepted it, and restores
 * the original map (Xvfb is disposable, but leave it tidy).
 */
#include <X11/Xlib.h>
#include "../../include/fdk/fdk.h"
#include <stdio.h>

int main(void)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("init failed: %s\n", fdk_last_error());
        return 2;
    }
    /* an X connection the FDK pump does not need, for an
     * independent read of the same map */
    Display *d = XOpenDisplay(NULL);
    if (!d)
        return 2;

    unsigned char map[32], raw[32];
    int n = fdk_pointer_button_map(map, sizeof map);
    printf("map: %d [", n);
    for (int i = 0; i < n; i++)
        printf("%d%s", map[i], i + 1 < n ? "," : "");
    printf("]\n");
    int failures = n < 3;

    if (n >= 3) {
        /* swap the middle and right logical buttons through FDK,
         * keeping every other entry: the server wants the whole
         * map, and Xvfb's pointer reports ten buttons */
        unsigned char swapped[32];
        for (int i = 0; i < n; i++)
            swapped[i] = map[i];
        swapped[1] = map[2];
        swapped[2] = map[1];
        if (fdk_pointer_set_button_map(swapped, n) != 0) {
            printf("set FAILED: %s\n", fdk_last_error());
            failures++;
        }
        unsigned char now[32];
        int m = fdk_pointer_button_map(now, sizeof now);
        printf("after: %d [%d,%d,%d]\n", m, now[0], now[1],
               now[2]);
        failures += !(m == n && now[1] == map[2] && now[2] == map[1]);
        /* the raw Xlib read must agree: the map is the server's,
         * not FDK's bookkeeping */
        int rn = XGetPointerMapping(d, raw, sizeof raw);
        failures += !(rn == n && raw[1] == map[2] && raw[2] == map[1]);
        printf("raw agrees: %s\n",
               rn == n && raw[1] == map[2] && raw[2] == map[1]
                            ? "yes" : "NO");
        /* restore */
        fdk_pointer_set_button_map(map, n);
    }
    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    XCloseDisplay(d);
    fdk_shutdown();
    return failures ? 1 : 0;
}

/*
 * tray_probe — drives the StatusNotifierItem tray path for the tests.
 * With a session bus present (dbus-run-session), fdk_tray_icon_create
 * connects, Hello's, registers with the watcher; the probe then polls
 * its own loop for N ms (the pump services the socket) and exits 0.
 * With NO bus it prints the honest failure line the suite also checks.
 *
 * --bus-ok      expect the icon to be created (a bus + watcher exist)
 * --no-bus     expect the honest NULL + fdk_last_error path
 * --activate   feed the shell's Activate call through the socket and
 *               expect on_activate to fire on the main thread
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"

static int activated;

static void on_tray_click(void *user)
{
    (void)user;
    activated++;
}

int main(int argc, char **argv)
{
    int expect_bus = 1; /* default: a bus should be there when asked */
    int test_activate = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--bus-ok") == 0) {
            expect_bus = 1;
        } else if (strcmp(argv[i], "--no-bus") == 0) {
            expect_bus = 0;
        } else if (strcmp(argv[i], "--activate") == 0) {
            test_activate = 1;
        } else {
            fprintf(stderr, "usage: %s [--bus-ok|--no-bus|--activate]\n",
                    argv[i]);
            return 2;
        }
    }

    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }

    /* a small 24x24 icon canvas: solid red, so set_icon has real bytes */
    fdk_canvas *icon = fdk_canvas_create(24, 24);
    if (icon)
        fdk_canvas_clear(icon, FDK_RGBA(255, 200, 40, 40));

    fdk_tray_icon *tray = fdk_tray_icon_create(icon, "FDK tray probe",
                                                on_tray_click, NULL);
    if (!tray) {
        fdk_canvas_destroy(icon);
        fdk_shutdown();
        printf("tray: create failed: %s\n", fdk_last_error());
        if (expect_bus) {
            printf("tray: FAIL (expected the bus path)\n");
            return 1;
        }
        printf("tray: PASS (no bus, honest failure)\n");
        return 0;
    }
    if (!expect_bus) {
        printf("tray: FAIL (expected no bus, got an icon)\n");
        fdk_tray_icon_destroy(tray);
        fdk_canvas_destroy(icon);
        fdk_shutdown();
        return 1;
    }
    fdk_tray_icon_set_icon(tray, icon);
    fdk_canvas_destroy(icon);
    printf("tray: icon registered\n");

    /* pump our own loop: the tray socket is serviced through the
     * backend pump (core.c's async_pump calls fdk__tray_pump) */
    fdk_event ev;
    for (int i = 0; i < 200; i++) {
        fdk_wait_event(&ev, 10);
        if (activated)
            break;
    }
    printf("tray: activated=%d\n", activated);
    printf("tray: %s\n", test_activate ? (activated >= 1 ? "PASS" : "FAIL")
                                       : "PASS (register only)");
    fdk_tray_icon_destroy(tray);
    fdk_shutdown();
    return test_activate && activated < 1;
}

/*
 * wl_clash — regression test for the libwayland-client symbol clash.
 *
 * libfdk.so once exported its dlsym'd libwayland function pointers
 * under the REAL names (wl_display_connect, wl_proxy_marshal, ...).
 * Every process that linked libfdk.so first got those still-NULL
 * variables interposed over the real libwayland-client, and the first
 * wl_display_connect() crashed through the null pointer (a plain
 * SIGSEGV, reproduced by linking this program with libfdk.so before
 * libwayland-client and calling connect on a nonexistent socket).
 *
 * The FDK_API / -fvisibility=hidden rules (include/fdk/fdk.h) and the
 * fdk__wl_ pointer prefix (src/wayland_client.h) make that impossible;
 * the selftest compiles this file TWICE — libfdk.so first and
 * libwayland-client first, both with --no-as-needed so both libraries
 * are always loaded — and both runs must get a clean NULL.
 */
#include <stdio.h>

#include "fdk/fdk.h"

struct wl_display;
extern struct wl_display *wl_display_connect(const char *name);

int main(void)
{
    /* an fdk_* call pulls the toolkit in for real: with --no-as-needed
     * both libraries are loaded in the process whatever the link order,
     * so a clash would be visible exactly here */
    const char *v = fdk_version_string();
    if (!v || !v[0]) {
        printf("fdk_version_string() returned nothing\n");
        return 2;
    }

    /* a socket that cannot exist: the only honest answer is NULL */
    struct wl_display *d = wl_display_connect("fdk-clash-definitely-not-here");
    if (d) {
        printf("connected to a nonexistent socket?!\n");
        return 3;
    }
    printf("clean NULL\n");
    return 0;
}

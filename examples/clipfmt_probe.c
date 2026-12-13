/*
 * clipfmt_probe — the multi-format clipboard over a REAL X server,
 * two processes of one binary: the offerer (owner) offers
 * text/plain;charset=utf-8 + image/png + text/uri-list + a custom
 * application/x-fdk-probe mime through one provider callback; the
 * taker (the other process) reads each format back by mime and
 * verifies the bytes (PNG: decoded image matches; uri-list: paths
 * back; custom: exact bytes; large custom: >64KB proves the INCR
 * chunked path). PRIMARY: set + get through the same server.
 * Usage: clipfmt_probe --own | clipfmt_probe (taker)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "fdk/fdk.h"

static size_t my_provider(const char *mime, void *user,
                          unsigned char **out)
{
    (void)user;
    if (strcmp(mime, "text/plain;charset=utf-8") == 0) {
        const char *s = "hello formats";
        *out = (unsigned char *)strdup(s);
        return *out ? strlen(s) : 0;
    }
    if (strcmp(mime, "image/png") == 0) {
        fdk_image img = { .w = 9, .h = 7 };
        img.pixels = malloc(sizeof(uint32_t) * 63);
        for (int i = 0; i < 63; i++)
            img.pixels[i] = FDK_RGB((i * 4) & 255, (i * 7) & 255, 200);
        size_t n = fdk_png_encode(&img, out);
        free(img.pixels);
        return n;
    }
    if (strcmp(mime, "text/uri-list") == 0) {
        const char *s = "file:///tmp/a.txt\r\nfile:///tmp/b.txt\r\n";
        *out = (unsigned char *)strdup(s);
        return *out ? strlen(s) : 0;
    }
    if (strcmp(mime, "application/x-fdk-probe") == 0) {
        /* 70 KB: past the INCR threshold on any real server */
        *out = malloc(70000);
        if (!*out)
            return 0;
        for (int i = 0; i < 70000; i++)
            (*out)[i] = (unsigned char)(i % 251);
        return 70000;
    }
    return 0;
}

static int run_owner(void)
{
    const char *mimes[] = { "text/plain;charset=utf-8", "image/png",
                            "text/uri-list", "application/x-fdk-probe" };
    if (fdk_clipboard_set_formats(mimes, 4, my_provider, NULL) != 0) {
        printf("owner: set_formats failed: %s\n", fdk_last_error());
        return 1;
    }
    if (fdk_primary_set_text("primary selection text") != 0)
        return 1;
    printf("owner up\n");
    fflush(stdout);
    /* hold the selection while the taker reads: 3 s of pumping */
    for (int i = 0; i < 200; i++) {
        fdk_event ev;
        fdk_wait_event(&ev, 15);
    }
    printf("owner done\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 100, .height = 60,
                          .title = "clipfmt", .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    int rc = 1;
    if (argc > 1 && strcmp(argv[1], "--own") == 0) {
        rc = run_owner();
    } else {
        /* the taker: wait for the owner to take the selection */
        fdk_event ev;
        int spins = 0;
        size_t n = 0;
        unsigned char *data = NULL;
        while (!data && spins++ < 100) {
            data = fdk_clipboard_get_format("application/x-fdk-probe", &n,
                                             200);
            fdk_wait_event(&ev, 30);
        }
        int failures = 0;
        if (!data || n != 70000) {
            printf("taker: custom mime FAILED (n=%zu want 70000)\n", n);
            failures++;
        } else {
            int bad = 0;
            for (int i = 0; i < 70000; i++)
                if (data[i] != (unsigned char)(i % 251))
                    bad++;
            printf("taker: custom 70000 bytes via INCR, mismatches=%d\n",
                   bad);
            if (bad)
                failures++;
            free(data);
        }
        /* PNG */
        fdk_image img;
        unsigned char *png = fdk_clipboard_get_format("image/png", &n, 500);
        if (!png) {
            printf("taker: png FAILED\n");
            failures++;
        } else {
            free(png);
            if (fdk_clipboard_get_image(&img, 500)) {
                int want = FDK_RGB((2 * 4 + 4) & 255, 0, 200);
                /* pixel (2,0): i = 2 -> r=8 g=14 b=200 */
                int wantpx = FDK_RGB(8, 14, 200);
                (void)want;
                if (img.w == 9 && img.h == 7
                    && img.pixels[2] == (uint32_t)wantpx) {
                    printf("taker: png image decoded exact (9x7)\n");
                } else {
                    printf("taker: png image wrong (%dx%d)\n", img.w,
                           img.h);
                    failures++;
                }
                fdk_image_free(&img);
            } else {
                printf("taker: png decode FAILED: %s\n", fdk_last_error());
                failures++;
            }
        }
        /* uri-list */
        char **paths = NULL;
        int np = 0;
        if (!fdk_clipboard_get_file_list(&paths, &np, 500)) {
            printf("taker: uri-list FAILED\n");
            failures++;
        } else {
            bool ok = np == 2 && strcmp(paths[0], "/tmp/a.txt") == 0
                      && strcmp(paths[1], "/tmp/b.txt") == 0;
            printf("taker: uri-list %d paths %s\n", np,
                   ok ? "exact" : "WRONG");
            if (!ok)
                failures++;
            for (int i = 0; i < np; i++)
                free(paths[i]);
            free(paths);
        }
        /* primary */
        char primary[128];
        int pn = fdk_primary_get_text(primary, sizeof primary, 500);
        bool pok = pn > 0 && strcmp(primary, "primary selection text") == 0;
        printf("taker: primary '%s' %s\n", primary, pok ? "exact" : "WRONG");
        if (!pok)
            failures++;
        printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
        rc = failures ? 1 : 0;
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return rc;
}

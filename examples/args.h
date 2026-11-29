/*
 * FDK examples — shared command-line handling (header-only).
 *
 * Every example accepts the same flags so the self-tests (and people) can
 * drive them identically:
 *
 *   --backend x11|wayland   force a backend (default: auto)
 *   --frames N              present N frames, then exit cleanly
 *   --dump FILE.ppm         write the final canvas as a PPM on exit
 *   --wait-close            ignore --frames and run until close is requested
 */
#ifndef FDK_EXAMPLE_ARGS_H
#define FDK_EXAMPLE_ARGS_H

#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    fdk_platform platform;
    int frames;        /* <= 0: no frame limit */
    const char *dump;  /* PPM path or NULL */
    bool wait_close;
} fdk_example_args;

static void fdk_example_usage(const char *prog)
{
    fprintf(stderr,
            "usage: %s [--backend x11|wayland] [--frames N] [--dump FILE.ppm] "
            "[--wait-close]\n",
            prog);
}

static bool fdk_example_parse(fdk_example_args *a, int argc, char **argv)
{
    a->platform = FDK_PLATFORM_AUTO;
    a->frames = 0;
    a->dump = NULL;
    a->wait_close = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            a->frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            a->dump = argv[++i];
        } else if (strcmp(argv[i], "--backend") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "x11") == 0) {
                a->platform = FDK_PLATFORM_X11;
            } else if (strcmp(v, "wayland") == 0) {
                a->platform = FDK_PLATFORM_WAYLAND;
            } else if (strcmp(v, "auto") == 0) {
                a->platform = FDK_PLATFORM_AUTO;
            } else {
                fprintf(stderr, "unknown backend \"%s\"\n", v);
                return false;
            }
        } else if (strcmp(argv[i], "--wait-close") == 0) {
            a->wait_close = true;
        } else {
            fdk_example_usage(argv[0]);
            return false;
        }
    }
    return true;
}

#endif /* FDK_EXAMPLE_ARGS_H */

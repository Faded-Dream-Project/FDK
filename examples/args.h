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
 *   --font PATH             load this font instead of the system default
 *   --size N                font pixel height (default 32)
 *   --rgba rgb|bgr|none     text antialiasing for an LCD panel of that
 *                           sub-pixel order, or grayscale (default: what
 *                           the platform reports, else grayscale)
 *   --csd 0|1               FDK's own title bar off/on (default: FDK_CSD,
 *                           on unless it is "0")
 *   --threads N             worker threads for the present pipeline
 *                           (fdk_set_render_threads; 0 = inline, the default)
 */
#ifndef FDK_EXAMPLE_ARGS_H
#define FDK_EXAMPLE_ARGS_H

#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    fdk_platform platform;
    int frames;        /* <= 0: no frame limit */
    const char *dump;  /* PPM path or NULL */
    bool wait_close;
    const char *font;  /* font path or NULL (system default) */
    int font_size;     /* px per em */
    int csd;           /* -1 = follow FDK_CSD, 0 = off, 1 = on */
    int threads;       /* worker threads for the present pipeline */
} fdk_example_args;

static void fdk_example_usage(const char *prog)
{
    fprintf(stderr,
            "usage: %s [--backend x11|wayland] [--frames N] [--dump FILE.ppm] "
            "[--wait-close] [--font FILE.ttf] [--size N] "
            "[--rgba rgb|bgr|none] [--csd 0|1]\n",
            prog);
}

static bool fdk_example_parse(fdk_example_args *a, int argc, char **argv)
{
    a->platform = FDK_PLATFORM_AUTO;
    a->frames = 0;
    a->dump = NULL;
    a->wait_close = false;
    a->font = NULL;
    a->font_size = 0; /* 0 = not given: the example picks its default */
    a->csd = -1;      /* follow FDK_CSD */
    a->threads = 0;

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
        } else if (strcmp(argv[i], "--font") == 0 && i + 1 < argc) {
            a->font = argv[++i];
        } else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            a->font_size = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--rgba") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            int m = strcasecmp(v, "rgb") == 0    ? FDK_SUBPIXEL_RGB
                    : strcasecmp(v, "bgr") == 0  ? FDK_SUBPIXEL_BGR
                    : strcasecmp(v, "none") == 0 ? FDK_SUBPIXEL_NONE
                                                : -1;
            if (m < 0) {
                fprintf(stderr, "unknown rgba \"%s\"\n", v);
                return false;
            }
            fdk_text_set_subpixel((fdk_subpixel)m);
        } else if (strcmp(argv[i], "--wait-close") == 0) {
            a->wait_close = true;
        } else if (strcmp(argv[i], "--csd") == 0 && i + 1 < argc) {
            a->csd = strcmp(argv[++i], "0") == 0 ? 0 : 1;
        } else if (strcmp(argv[i], "--threads") == 0 && i + 1 < argc) {
            a->threads = atoi(argv[++i]);
        } else {
            fdk_example_usage(argv[0]);
            return false;
        }
    }
    return true;
}

/* the flags above that take a value: an example that picks its own
 * positional arguments out of argv skips the value after one of these */
static inline bool fdk_example_takes_value(const char *flag)
{
    static const char *const with_value[] = { "--backend", "--frames", "--dump", "--font",
                                              "--size", "--rgba", "--csd", "--threads", NULL };
    for (int i = 0; with_value[i]; i++)
        if (flag && strcmp(flag, with_value[i]) == 0)
            return true;
    return false;
}

/* Every system font, as many as the enumeration finds (a fixed cap hides
 * the fonts that sort late: an installed CJK family is often the
 * thousandth file). The caller frees the array; *n is its length, 0
 * when there are none or the memory is short. */
static inline fdk_font_info *fdk_example_fonts(int *n)
{
    *n = 0;
    int total = fdk_font_enumerate(NULL, 0);
    if (total <= 0)
        return NULL;
    fdk_font_info *all = malloc((size_t)total * sizeof *all);
    if (!all)
        return NULL;
    int got = fdk_font_enumerate(all, total);
    if (got <= 0) {
        free(all);
        return NULL;
    }
    *n = got;
    return all;
}

/* the desc.csd value for the parsed flags */
static inline fdk_csd_mode fdk_example_csd(const fdk_example_args *a)
{
    if (a->csd == 1)
        return FDK_CSD_ON;
    if (a->csd == 0)
        return FDK_CSD_OFF;
    return FDK_CSD_DEFAULT;
}

#endif /* FDK_EXAMPLE_ARGS_H */

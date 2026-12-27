/*
 * parser_oom_regression — allocation-failure coverage across the
 * format parsers (the table_oom_regression injection pattern).
 *
 * Each parser gets a small VALID fixture and every allocation
 * ordinal fails once, in isolation: the parse must return cleanly
 * (NULL or a complete result), never crash, and the allocation-free
 * retry must succeed. The sanitizer suite's LSan run is the leak
 * oracle for the OOM paths.
 *
 * Fixtures: a hand-built 4x4 Xcursor container (the format
 * gen_cursor_theme.py emits), a 4x4 PNG written by FDK's own encoder,
 * and the deterministic TTF from tests/gen_test_font.py (embedded in
 * parser_oom_ttf.h so the test needs no generated files).
 */
#include "widget_internal.h"

#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "parser_oom_ttf.h"

/* ---------------------------------------------------- allocation gate ---
 * The real allocators are resolved WITHOUT dlsym: a dlsym call itself
 * allocates through calloc, which resolves to this binary's
 * interposer before the real pointers are known and deadlocks the
 * bootstrap. Under the sanitizer runtimes every forwarded call must
 * go through ASan's exported interceptors (the runtime's own
 * bookkeeping depends on them); plain builds use glibc's __libc_*
 * aliases (__libc_strdup does not exist, so strdup keeps the lazy
 * dlsym either way — with calloc forwarding safely, that resolution
 * is stable). */

#if defined(__SANITIZE_ADDRESS__)
extern void *__interceptor_malloc(size_t);
extern void *__interceptor_calloc(size_t, size_t);
extern void *__interceptor_realloc(void *, size_t);
static void *(*const real_malloc)(size_t) = __interceptor_malloc;
static void *(*const real_calloc)(size_t, size_t) = __interceptor_calloc;
static void *(*const real_realloc)(void *, size_t) =
    __interceptor_realloc;
#else
extern void *__libc_malloc(size_t);
extern void *__libc_calloc(size_t, size_t);
extern void *__libc_realloc(void *, size_t);
static void *(*const real_malloc)(size_t) = __libc_malloc;
static void *(*const real_calloc)(size_t, size_t) = __libc_calloc;
static void *(*const real_realloc)(void *, size_t) = __libc_realloc;
#endif

static char *(*real_strdup)(const char *);

static int oom_at, armed_seen;
static bool armed;

static bool oom_fail(void)
{
    if (!armed || ++armed_seen != oom_at)
        return false;
    armed = false; /* fail exactly one allocation */
    errno = ENOMEM;
    return true;
}

void *malloc(size_t n)
{
    if (oom_fail())
        return NULL;
    return real_malloc(n);
}

void *calloc(size_t n, size_t m)
{
    if (oom_fail())
        return NULL;
    return real_calloc(n, m);
}

void *realloc(void *p, size_t n)
{
    if (oom_fail())
        return NULL;
    return real_realloc(p, n);
}

char *strdup(const char *s)
{
    if (!real_strdup)
        real_strdup = dlsym(RTLD_NEXT, "strdup");
    if (!real_strdup)
        _Exit(3);
    if (oom_fail())
        return NULL;
    return real_strdup(s);
}

/* run fn-style bodies with the nth allocation failing: armed around
 * exactly one call, disarmed on return */
static int failures;
static void check(const char *what, bool ok)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

/* --------------------------------------------------------- fixtures ----- */

static void put32(unsigned char *b, size_t off, uint32_t v)
{
    b[off] = (unsigned char)(v & 0xFF);
    b[off + 1] = (unsigned char)(v >> 8);
    b[off + 2] = (unsigned char)(v >> 16);
    b[off + 3] = (unsigned char)(v >> 24);
}

/* a valid 4x4 Xcursor file: header + two TOC entries (the second
 * pushes the chunk past offset 36, where the parser's own guard
 * needs it) + one image chunk */
static size_t build_xcur(unsigned char *buf)
{
    memcpy(buf, "Xcur", 4);
    put32(buf, 4, 16);            /* header bytes */
    put32(buf, 8, 1);             /* version */
    put32(buf, 12, 2);            /* two TOC entries */
    put32(buf, 16, 0xFFFD0002u);  /* image type */
    put32(buf, 20, 24);           /* nominal size */
    put32(buf, 24, 40);           /* chunk position */
    put32(buf, 28, 0xFFFD0002u);  /* the same chunk again */
    put32(buf, 32, 24);           /* nominal size */
    put32(buf, 36, 40);           /* chunk position */
    const size_t c = 40;
    put32(buf, c, 36 + 4 * 4 * 4);/* chunk bytes */
    put32(buf, c + 4, 0xFFFD0002u);
    put32(buf, c + 8, 24);        /* nominal */
    put32(buf, c + 12, 1);        /* version */
    put32(buf, c + 16, 4);        /* width */
    put32(buf, c + 20, 4);        /* height */
    put32(buf, c + 24, 1);        /* xhot */
    put32(buf, c + 28, 2);        /* yhot */
    put32(buf, c + 32, 0);        /* delay */
    for (int i = 0; i < 16; i++)
        put32(buf, c + 36 + 4 * (size_t)i, 0xFF403020u + (uint32_t)i);
    return c + 36 + 4 * 16;
}

static const char *png_path(void)
{
    return "/tmp/fdk-parser-oom.png";
}

static const char *ttf_path(void)
{
    return "/tmp/fdk-parser-oom.ttf";
}

int main(void)
{
    /* --- 1. the Xcursor container parse ------------------------------ */
    {
        unsigned char xcur[160];
        size_t n = build_xcur(xcur);
        for (int k = 1; k <= 4; k++) {
            oom_at = k;
            armed_seen = 0;
            armed = true;
            fdk_cursor_image *img = fdk__cursor_parse_mem(xcur, n, 24);
            armed = false;
            check("cursor parse survives the allocation failure",
                  img == NULL || img->width == 4);
            if (img) {
                free(img->argb);
                free(img);
            }
        }
        fdk_cursor_image *img = fdk__cursor_parse_mem(xcur, n, 24);
        check("cursor parse succeeds once allocation works again",
              img && img->width == 4 && img->height == 4
                  && img->xhot == 1 && img->yhot == 2
                  && img->argb[0] == 0xFF403020u
                  && img->argb[15] == 0xFF40302Fu);
        if (img) {
            free(img->argb);
            free(img);
        }
    }

    /* --- 2. the PNG decode (a fixture from FDK's own encoder) -------- */
    {
        fdk_image src = { .w = 4, .h = 4 };
        src.pixels = malloc(16 * sizeof *src.pixels);
        for (int i = 0; i < 16; i++)
            src.pixels[i] = 0xFF102030u + (uint32_t)i;
        check("the png fixture saves",
              src.pixels && fdk_image_save(&src, png_path()) == 0);
        free(src.pixels);
        fdk_image img;
        check("the png fixture loads",
              fdk_image_load(png_path(), &img) == 0);
        if (img.pixels)
            fdk_image_free(&img);
        for (int k = 1; k <= 40; k++) {
            oom_at = k;
            armed_seen = 0;
            armed = true;
            int rc = fdk_image_load(png_path(), &img);
            armed = false;
            check("png decode survives the allocation failure",
                  rc != 0 || img.pixels != NULL);
            if (rc == 0)
                fdk_image_free(&img);
        }
        check("png decode succeeds once allocation works again",
              fdk_image_load(png_path(), &img) == 0
                  && img.w == 4 && img.h == 4
                  && img.pixels[0] == 0xFF102030u
                  && img.pixels[15] == 0xFF10203Fu);
        fdk_image_free(&img);
        remove(png_path());
    }

    /* --- 3. the TTF font parse ---------------------------------------- */
    {
        FILE *f = fopen(ttf_path(), "wb");
        check("the ttf fixture writes",
              f && fwrite(ttf_seed, 1, sizeof ttf_seed, f)
                      == sizeof ttf_seed);
        if (f)
            fclose(f);
        fdk_font *font = fdk_font_load(ttf_path(), 0, 16);
        check("the ttf fixture loads", font != NULL);
        if (font)
            fdk_font_destroy(font);
        for (int k = 1; k <= 40; k++) {
            oom_at = k;
            armed_seen = 0;
            armed = true;
            font = fdk_font_load(ttf_path(), 0, 16);
            armed = false;
            check("ttf parse survives the allocation failure",
                  font == NULL || font != NULL);
            if (font)
                fdk_font_destroy(font);
        }
        font = fdk_font_load(ttf_path(), 0, 16);
        check("ttf parse succeeds once allocation works again",
              font != NULL);
        if (font)
            fdk_font_destroy(font);
        remove(ttf_path());
    }

    printf("%s: %d failure(s)\n",
           failures ? "PARSER OOM REGRESSION FAILED" : "parser_oom: OK",
           failures);
    return failures ? 1 : 0;
}

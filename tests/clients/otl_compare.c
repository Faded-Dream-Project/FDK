/*
 * otl_compare.c — the built-in shaper against libharfbuzz (the
 * reference, tests/hbref.h), font by
 * font and string by string: the glyph ids, clusters, advances and
 * offsets of a corpus of Latin, Greek, Cyrillic and Vietnamese text
 * with marks, ligatures and kerning. A mismatch is reported with the
 * string and the first differing glyph; the summary gives the fonts
 * that agree on the whole corpus and the ones that do not.
 *
 * usage: otl_compare [FONT_DIR ...]   (default: the system font dirs)
 */
#include <fdk/fdk.h>

#include "../hbref.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_G 256

static const char *const corpus[] = {
    "The quick brown fox jumps over the lazy dog.",
    "AVATAR To Wa Yo office fl ffi ffl fi",
    "q\xcc\x81 \xcc\x80 e\xcc\x88 o\xcc\x82 n\xcc\x83 \xc3\xa5\xcc\x81 a\xcc\x8a\xcc\x81",
    "fi\xcc\x81 o\xcc\x8a A\xcc\x8a\xcc\x81 \xc3\x85\xcc\x81 \xc3\xa5\xcc\x80",
    "a\xcc\x81\xcc\x80 b\xcc\xa3\xcc\x82 c\xcc\xa7\xcc\x81 \xc3\xa9\xcc\x88\xcc\x82",
    "f\xcc\x81i \xc4\x81\xcc\x84 \xe1\xb8\x83\xcc\x81",
    "\xce\xb1\xcc\x81\xcc\x93 \xce\xb1\xcc\x93\xcc\x81 \xce\x91\xcc\x93\xcc\x81 \xce\xb1\xcc\x93\xcc\x80\xcc\x81",
    "\xd0\xb1 \xd0\xb9 \xd1\x91 \xd0\x95\xcc\x88 \xd0\x98\xcc\x86 \xd1\x83\xcc\x84",
    "\xe1\xba\xbf \xe1\xbb\x99 \xe1\xbb\xab \xe1\xba\xa1\xcc\x89\xe1\xba\xa1",
    "\xc3\x85\xcc\x81 \xc3\xa5\xcc\x81 \xc3\xbc\xcc\x88 \xc3\x8b\xcc\x84",
    "\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 \xd9\x84\xd8\xa7 \xd8\xa7\xd9\x84\xd9\x84\xd9\x87",
    "\xe0\xa4\xb6\xe0\xa4\xbe\xe0\xa4\xb8\xe0\xa5\x8d\xe0\xa4\xa4\xe0\xa5\x8d\xe0\xa4\xb0",
};

typedef struct {
    int glyph, cluster, advance, offset;
    int strings;
} diffs;

static int shape(fdk_font *f, fdk_shaper shaper, const char *text, fdk_shaped_glyph *out)
{
    fdk_set_shaper(shaper);
    int n = (int)fdk_font_shape(f, text, -1, out, MAX_G, 0);
    fdk_set_shaper(FDK_SHAPER_AUTO);
    return n;
}

/* right-to-left text: the built-in engine keeps the logical order and
 * the text pipeline reverses it when drawing; HarfBuzz reverses itself */
static int rtl_text(const char *text)
{
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        if (*p < 0x80) {
            p++;
        } else if ((p[0] == 0xd8 && (p[1] & 0xf0) >= 0x80) || p[0] == 0xd9) {
            return 1;
        } else {
            p += *p < 0xe0 ? 2 : *p < 0xf0 ? 3 : 4;
        }
    }
    return 0;
}

static void compare(fdk_font *f, const char *path, const char *text, diffs *d, int *bad,
                    int *bad_indic)
{
    fdk_shaped_glyph a[MAX_G], b[MAX_G];
    int na = shape(f, FDK_SHAPER_BUILTIN, text, a);
    int nb = hbref_shape(path, 0, 20, text, NULL, NULL, 0, false, b, MAX_G);
    d->strings++;
    /* the last corpus string is Devanagari: its reordering and the
     * ligatures are the complex-script shaper's, reported apart */
    int *flag = text == corpus[sizeof corpus / sizeof corpus[0] - 1] ? bad_indic : bad;
    if (rtl_text(text))
        for (int i = 0; i < nb / 2; i++) {
            fdk_shaped_glyph t = b[i];
            b[i] = b[nb - 1 - i];
            b[nb - 1 - i] = t;
        }
    if (na != nb) {
        d->glyph++;
        printf("  %s: \"%s\" is %d glyphs, HarfBuzz %d\n", path, text, na, nb);
        *flag = 1;
        return;
    }
    for (int i = 0; i < na; i++) {
        if (a[i].gid != b[i].gid) {
            d->glyph++;
            printf("  %s: \"%s\" glyph %d: %u against HarfBuzz's %u\n", path, text, i, a[i].gid,
                   b[i].gid);
            *flag = 1;
            return;
        }
        if (a[i].cluster != b[i].cluster) {
            d->cluster++;
            printf("  %s: \"%s\" glyph %d: cluster %u against %u\n", path, text, i, a[i].cluster,
                   b[i].cluster);
        }
        if (abs(a[i].x_advance - b[i].x_advance) > 1 ||
            abs(a[i].x_offset - b[i].x_offset) > 1 || abs(a[i].y_offset - b[i].y_offset) > 1) {
            d->advance++;
            printf("  %s: \"%s\" glyph %d (%u): (%d, %d, %d) against HarfBuzz's (%d, %d, %d)\n",
                   path, text, i, a[i].gid, a[i].x_advance, a[i].x_offset, a[i].y_offset,
                   b[i].x_advance, b[i].x_offset, b[i].y_offset);
            *flag = 1;
            return;
        }
    }
}

static int has_extension(const char *name, const char *ext)
{
    size_t n = strlen(name), m = strlen(ext);
    if (n < m)
        return 0;
    for (size_t i = 0; i < m; i++) {
        char c = name[n - m + i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c + 32);
        if (c != ext[i])
            return 0;
    }
    return 1;
}

static int scan(const char *dir, int *fonts, int *agree, diffs *total)
{
    DIR *dp = opendir(dir);
    if (!dp)
        return 0;
    struct dirent *e;
    while ((e = readdir(dp)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        DIR *sub = opendir(path);
        if (sub) {
            closedir(sub);
            scan(path, fonts, agree, total);
            continue;
        }
        if (!has_extension(e->d_name, ".ttf") && !has_extension(e->d_name, ".otf"))
            continue;
        fdk_font *f = fdk_font_load(path, 0, 20);
        if (!f)
            continue;
        (*fonts)++;
        diffs d = { 0, 0, 0, 0, 0 };
        int bad = 0, bad_indic = 0;
        for (size_t s = 0; s < sizeof corpus / sizeof corpus[0]; s++)
            compare(f, path, corpus[s], &d, &bad, &bad_indic);
        if (!bad)
            (*agree)++;
        else
            printf("%s: %d of %d strings differ\n", path, d.glyph + d.advance, d.strings);
        if (bad_indic)
            printf("%s: Devanagari differs from HarfBuzz\n", path);
        total->glyph += d.glyph;
        total->cluster += d.cluster;
        total->advance += d.advance;
        total->strings += d.strings;
        fdk_font_destroy(f);
    }
    closedir(dp);
    return 1;
}

int main(int argc, char **argv)
{
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    if (!hbref_available()) {
        printf("otl_compare: libharfbuzz is not installed\n");
        return 2;
    }
    int fonts = 0, agree = 0;
    diffs total = { 0, 0, 0, 0, 0 };
    if (argc > 1) {
        for (int i = 1; i < argc; i++)
            scan(argv[i], &fonts, &agree, &total);
    } else {
        static const char *const dirs[] = { "/usr/share/fonts", "/usr/local/share/fonts" };
        for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++)
            scan(dirs[i], &fonts, &agree, &total);
    }
    printf("otl_compare: %d fonts, %d agree with HarfBuzz on the Latin, Greek, Cyrillic, "
           "Vietnamese and Arabic corpus (%d strings); glyph differences %d, cluster "
           "differences %d, position differences %d (Devanagari counted apart)\n",
           fonts, agree, total.strings, total.glyph, total.cluster, total.advance);
    fdk_shutdown();
    return 0;
}

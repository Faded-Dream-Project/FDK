/*
 * win1256_regression — the Arabic fonts that Windows shipped before
 * Unicode cmaps (Traditional Arabic, Simplified Arabic and their kin):
 * glyphs numbered after the code page and no GSUB, shaped through the
 * glyph table of HarfBuzz's Windows-1256 fallback (src/arabic_win1256.inc).
 * A generated font (tests/gen_arabic_win1256_font.py) is shaped and its
 * glyphs checked by hand: the positional forms of each joining type, the
 * lam-alef ligatures with every alef, the marks passed over by the forms
 * and the ligatures, the ligatures of shadda with a vowel mark, and a
 * font that misses one detection glyph staying unjoined. libharfbuzz
 * carries the fallback in its Windows builds only: when the installed
 * library has it, every string is compared with its result.
 */
#include "fdk_font.h"
#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_WIN1256_FIXTURE
#define FDK_WIN1256_FIXTURE "build/win1256.ttf"
#endif
#ifndef FDK_WIN1256_UNDETECTED
#define FDK_WIN1256_UNDETECTED "build/win1256_undetected.ttf"
#endif

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("win1256_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

/* the strings and the glyphs they must shape to */
static const struct {
    const char *text;
    const char *name;
    int n;
    uint16_t gid[6];
} cases[] = {
    { "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85", "seen lam alef meem", 3, { 13, 170, 227 } },
    { "\xD9\x84\xD8\xA7", "lam alef", 1, { 165 } },
    { "\xD9\x84\xD9\x84\xD8\xA7", "lam lam alef", 2, { 141, 170 } },
    { "\xD9\x84\xD8\xA3", "lam alef with hamza above", 1, { 178 } },
    { "\xD9\x84\xD8\xA2", "lam alef with madda", 1, { 180 } },
    { "\xD9\x84\xD8\xA5", "lam alef with hamza below", 1, { 252 } },
    { "\xD8\xB3\xD8\xA5", "seen alef with hamza below (no ligature)", 2, { 13, 3 } },
    { "\xD8\xA7\xD8\xA8", "alef beh", 2, { 199, 200 } },
    { "\xD8\xA8\xD8\xA7", "beh alef (the final alef is glyph 0)", 2, { 4, 0 } },
    { "\xD8\xA8\xD8\xA3", "beh alef with hamza above", 2, { 4, 1 } },
    { "\xD8\xA8\xD8\xA8\xD8\xA8", "beh beh beh", 3, { 4, 4, 200 } },
    { "\xD8\xB9\xD8\xB9\xD8\xB9", "ain ain ain", 3, { 27, 28, 29 } },
    { "\xD8\xB7\xD8\xAE\xD8\xAD\xD8\xAC", "tah khah hah jeem: four forms", 4, { 11, 9, 7, 159 } },
    { "\xD8\xA6\xD8\xA6", "yeh with hamza twice", 2, { 162, 181 } },
    { "\xD8\xA8\xD9\x8E\xD8\xA8", "beh fatha beh", 3, { 4, 243, 200 } },
    { "\xD8\xA8\xD9\x91\xD8\xA8", "beh shadda beh", 3, { 4, 248, 200 } },
    { "\xD8\xA8\xD9\x91\xD9\x8E\xD8\xA8", "beh shadda fatha beh", 3, { 4, 172, 200 } },
    { "\xD8\xA8\xD9\x91\xD9\x8F\xD8\xA8", "beh shadda damma beh", 3, { 4, 173, 200 } },
    { "\xD8\xA8\xD9\x91\xD9\x90\xD8\xA8", "beh shadda kasra beh", 3, { 4, 175, 200 } },
    { "\xD9\x84\xD9\x8E\xD8\xA7", "lam fatha alef", 2, { 165, 243 } },
    { "\xD9\x84\xD8\xA7 \xD9\x84\xD8\xA7", "two lam alefs and a space", 3, { 165, 1, 165 } },
    { "\xD8\xAF", "dal", 1, { 207 } },
    { "\xD8\xAF\xD8\xAF", "dal dal", 2, { 207, 207 } },
    { "\xD9\x8E", "a fatha alone", 1, { 243 } },
    { "\xD8\xB5\xD9\x84\xD9\x91\xD9\x89", "sad lam shadda alef maksura", 4, { 15, 141, 248, 160 } },
};

static int shape(fdk_font *f, const char *text, fdk_shaped_glyph *out, int cap)
{
    return (int)fdk_font_shape(f, text, -1, out, cap, 0);
}

int main(void)
{
    size_t size = 0, size2 = 0;
    uint8_t *data = hbref_read(FDK_WIN1256_FIXTURE, &size);
    uint8_t *other = hbref_read(FDK_WIN1256_UNDETECTED, &size2);
    if (!data || !other) {
        printf("win1256_regression: cannot read " FDK_WIN1256_FIXTURE "\n");
        free(data);
        free(other);
        return 1;
    }
    fdk_font *f = fdk_font_load_mem(data, size, 0, 20);
    CHECK(f != NULL, "the font loads");
    fdk_font *g = fdk_font_load_mem(other, size2, 0, 20);
    CHECK(g != NULL, "the undetected copy loads");
    if (!f || !g) {
        free(data);
        free(other);
        return 1;
    }
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        fdk_shaped_glyph out[8];
        int n = shape(f, cases[c].text, out, 8);
        CHECK(n == cases[c].n, "\"%s\": %d glyphs, expected %d", cases[c].name, n, cases[c].n);
        for (int i = 0; i < n && i < cases[c].n; i++)
            CHECK(out[i].gid == cases[c].gid[i], "\"%s\" glyph %d: %u, expected %u", cases[c].name,
                  i, out[i].gid, cases[c].gid[i]);
        /* the advances follow the glyphs (400 + 50 * (glyph mod 7) units,
         * 1.28 units to a pixel at 20 px, rounded), the marks' are zero */
        for (int i = 0; i < n && i < 8; i++) {
            int units = out[i].gid == 1 ? 300 : 400 + 50 * (out[i].gid % 7);
            if (out[i].x_advance == 0 && i < cases[c].n &&
                (cases[c].gid[i] >= 243 || cases[c].gid[i] == 172 || cases[c].gid[i] == 173 ||
                 cases[c].gid[i] == 175))
                continue; /* a vowel mark or a shadda ligature */
            double px = units * 20.0 / 1000.0;
            int adv = (int)(px * 64 + 0.5);
            CHECK(abs(out[i].x_advance - adv) <= 1, "\"%s\" glyph %d (%u): advance %d, expected %d",
                  cases[c].name, i, out[i].gid, out[i].x_advance, adv);
        }
    }
    /* the copy that misses the sukun glyph: not a Windows-1256 font, the
     * letters stay as the cmap gives them */
    {
        fdk_shaped_glyph out[8];
        int n = shape(g, "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85", out, 8);
        static const uint16_t plain[] = { 211, 225, 199, 227 };
        CHECK(n == 4, "the undetected copy: %d glyphs", n);
        for (int i = 0; i < n && i < 4; i++)
            CHECK(out[i].gid == plain[i], "the undetected copy glyph %d: %u, expected %u", i,
                  out[i].gid, plain[i]);
    }
    /* libharfbuzz, when its build carries the fallback */
    int reference = 0;
    if (hbref_available()) {
        fdk_shaped_glyph h[8];
        int m = hbref_shape_data(data, size, 0, 20, cases[0].text, NULL, NULL, 0, false, h, 8);
        if (m == 3 && h[0].gid == 227 && h[2].gid == 13)
            reference = 1;
        else
            printf("win1256_regression: libharfbuzz here shapes without the Windows-1256 "
                   "fallback (%d glyphs): the reference is skipped\n", m);
    }
    if (reference) {
        for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
            fdk_shaped_glyph a[8], h[8];
            int n = shape(f, cases[c].text, a, 8);
            int m = hbref_shape_data(data, size, 0, 20, cases[c].text, NULL, NULL, 0, false, h, 8);
            CHECK(m == n, "\"%s\": %d glyphs, HarfBuzz %d", cases[c].name, n, m);
            for (int i = 0; i < n && i < m; i++)
                CHECK(a[i].gid == h[m - 1 - i].gid && abs(a[i].x_advance - h[m - 1 - i].x_advance) <= 1,
                      "\"%s\" glyph %d: %u (%d), HarfBuzz %u (%d)", cases[c].name, i, a[i].gid,
                      a[i].x_advance, h[m - 1 - i].gid, h[m - 1 - i].x_advance);
        }
    }
    fdk_font_destroy(f);
    fdk_font_destroy(g);
    free(data);
    free(other);
    printf("win1256_regression: %s%s\n", fails ? "FAILED" : "all checks passed",
           reference ? " (and HarfBuzz agrees on every string)"
                     : " (the libharfbuzz comparison needs a Windows build of it)");
    return fails ? 1 : 0;
}

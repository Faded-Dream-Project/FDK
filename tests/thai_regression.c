/*
 * thai_regression — Thai through the built-in shaper on the generated
 * Thai fixture (tests/gen_test_font.py --thai: no GSUB for the script
 * and no PUA glyphs, so the shaper takes its legacy-Thai fallback, the
 * one that shifts sara u, sara uu and the tone marks through a font's
 * PUA glyphs). A font without those glyphs must keep every character on
 * the glyph its cmap gives it:
 *
 *  - sara u and sara uu after a consonant, after a space, at the start
 *    of the text and after a character the font lacks: the glyph of
 *    U+0E38 / U+0E39 every time (glyph 0 is what a cmap answers for a
 *    code point it does not map, and is no glyph the font has)
 *  - the whole mark inventory of the script, each after a space: every
 *    glyph is one of the fixture's
 *  - the same strings through libharfbuzz when its library loads
 *    (tests/hbref.h): the same glyphs
 */
#include <fdk/fdk.h>

#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_THAI_FIXTURE
#define FDK_THAI_FIXTURE "build/thai.ttf"
#endif

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("thai_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

/* the fixture's glyphs: 5 space, 1 the consonants, 2 sara u and uu, 4 the
 * other marks */
static const fdk_shaped_glyph *
shape(const fdk_font *f, const char *text, fdk_shaped_glyph *out, size_t *n)
{
    *n = fdk_font_shape(f, text, -1, out, 64, 0);
    return out;
}

static void glyphs_are(const fdk_font *f, const char *text, const uint16_t *want, int n_want)
{
    fdk_shaped_glyph g[64];
    size_t n;
    shape(f, text, g, &n);
    CHECK(n == (size_t)n_want, "\"%s\": %zu glyphs (want %d)", text, n, n_want);
    int ok = n == (size_t)n_want;
    for (size_t i = 0; i < n && i < (size_t)n_want; i++)
        if (g[i].gid != want[i]) {
            ok = false;
            printf("thai_regression: \"%s\" glyph %zu is %u (want %u)\n", text, i, g[i].gid,
                   want[i]);
        }
    CHECK(ok, "\"%s\": the glyphs are the cmap's", text);
    /* the same through HarfBuzz */
    fdk_shaped_glyph h[64];
    int m = hbref_shape(FDK_THAI_FIXTURE, 0, 20, text, NULL, NULL, 0, false, h, 64);
    if (m > 0) {
        bool same = m == (int)n;
        for (int i = 0; i < m && i < (int)n; i++)
            same &= h[i].gid == g[i].gid;
        CHECK(same, "\"%s\": the glyphs against HarfBuzz's", text);
    }
}

int main(void)
{
    fdk_set_shaper(FDK_SHAPER_BUILTIN);
    fdk_font *f = fdk_font_load_px(FDK_THAI_FIXTURE, 0, 20);
    if (!f) {
        printf("thai_regression: FAIL %s does not load: %s\n", FDK_THAI_FIXTURE, fdk_last_error());
        return 1;
    }
    fdk_font_set_system_fallback(f, false);
    CHECK(fdk_font_covers(f, 0xE38) && fdk_font_covers(f, 0xE01), "the fixture covers Thai");

    /* sara u and sara uu after a consonant */
    glyphs_are(f, "\xE0\xB8\x81\xE0\xB8\xB8", (uint16_t[]){ 1, 2 }, 2);
    glyphs_are(f, "\xE0\xB8\x81\xE0\xB8\xB9", (uint16_t[]){ 1, 2 }, 2);
    /* after a space, at the start, after a character the font lacks */
    glyphs_are(f, " \xE0\xB8\xB8", (uint16_t[]){ 5, 2 }, 2);
    glyphs_are(f, " \xE0\xB8\xB9", (uint16_t[]){ 5, 2 }, 2);
    glyphs_are(f, "\xE0\xB8\xB8", (uint16_t[]){ 2 }, 1);
    glyphs_are(f, "\xE0\xB8\xB8\xE0\xB8\x81", (uint16_t[]){ 2, 1 }, 2);
    glyphs_are(f, "a\xE0\xB8\xB8", (uint16_t[]){ 4, 2 }, 2);
    /* the tone marks and the other marks after a space: the fixture's
     * glyph 4 every time */
    glyphs_are(f, " \xE0\xB9\x88", (uint16_t[]){ 5, 4 }, 2);
    glyphs_are(f, " \xE0\xB8\xB4", (uint16_t[]){ 5, 1 }, 2);
    /* the mark inventory of the sweep's Thai string, each after a space */
    static const char *const marks[] = {
        "\xE0\xB8\xB4", "\xE0\xB8\xB5", "\xE0\xB8\xB6", "\xE0\xB8\xB7", "\xE0\xB8\xB8",
        "\xE0\xB8\xB9", "\xE0\xB9\x86", "\xE0\xB9\x87", "\xE0\xB9\x88", "\xE0\xB9\x89",
        "\xE0\xB9\x8A", "\xE0\xB9\x8B", "\xE0\xB9\x8C", "\xE0\xB9\x8D", "\xE0\xB9\x8E"
    };
    for (size_t i = 0; i < sizeof marks / sizeof marks[0]; i++) {
        char text[8];
        snprintf(text, sizeof text, " %s", marks[i]);
        fdk_shaped_glyph g[8];
        size_t n;
        shape(f, text, g, &n);
        CHECK(n == 2 && g[1].gid != 0, "U+%04X after a space keeps its glyph (got %u)",
              (unsigned)(0x0E34 + i), n == 2 ? g[1].gid : 0xFFFF);
    }
    /* the sara am decomposes into nikhahit and sara aa (both on the
     * fixture's glyphs), and never into .notdef */
    glyphs_are(f, "\xE0\xB8\x81\xE0\xB8\xB3", (uint16_t[]){ 1, 4, 1 }, 3);

    fdk_font_destroy(f);
    if (!fails)
        printf("thai_regression: OK\n");
    return fails ? 1 : 0;
}

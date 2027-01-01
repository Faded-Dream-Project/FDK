/*
 * indic_regression — the Devanagari shaper on the generated test font
 * (tests/gen_indic_font.py: boxes for the glyphs the strings use and the
 * forms its GSUB substitutes them with), against expectations that need
 * no reference and, when its library loads, against HarfBuzz
 * (tests/hbref.h): glyphs, clusters, advances and offsets at 20 pixels.
 *
 *  - the pre-base matra moves before its base: a 'pres' ligature keyed
 *    on the reordered pair forms (कि is one glyph) and a base with no such
 *    ligature comes out after the matra (ति)
 *  - the reph: र्कि is ki + reph, र्क is ka_reph + reph (the reph follows
 *    the consonant and attaches above it); the chaining context that
 *    forms ka_reph has two input glyphs and reaches, through its
 *    recursion, a lookup no feature lists
 *  - the below-base form (क्य is ka + ya_sub) and the half form (क्त is
 *    ka_half + ta)
 *  - the explicit halant before a ZWNJ (क्‌ is ka + halant + ZWNJ) and
 *    the ZWJ form (क्‍ and र्‍ are one glyph each)
 *  - nukta (क़ is ka_nukta)
 *  - broken clusters get a dotted circle: ि is i + dotted circle (the
 *    circle follows the pre-base matra), ् is dotted circle + halant,
 *    ़ is dotted circle + nukta
 *  - the vowel constraint अॆ is a + dotted circle + e
 *  - the mark filtering set: का ligates (the vowel sign is in the set
 *    its lookup names), कु does not (the vowel sign is not in its set)
 *    and attaches at the anchor instead
 *  - an ignore-marks lookup does not ligate या
 *  - kerning reaches across a ZWJ (क‍ा)
 *  - the default ignorables come out as the space glyph with no advance
 *  - every glyph of a syllable shares one cluster
 *  - Latin on the same font: é is e + acute; ế (the font has neither the
 *    composed character nor the decomposed pair) is one .notdef
 */
#include <fdk/fdk.h>

#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_INDIC_FIXTURE
#define FDK_INDIC_FIXTURE "build/indic.ttf"
#endif

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("indic_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

/* one expected glyph: the glyph id, the cluster, the advance and the
 * offset (26.6 pixels at 20 pixels: one font unit is 1.28) */
typedef struct {
    uint32_t gid, cluster;
    int adv, x, y;
} want;

#define G(gid, cluster, adv) { gid, cluster, adv, 0, 0 }
#define O(gid, cluster, adv, x, y) { gid, cluster, adv, x, y }

/* the glyph ids of the generated font (tests/gen_indic_font.py) */
enum {
    NOTDEF = 0, SPACE = 1, DOTTED_CIRCLE = 2, KA = 3, RA = 4, YA = 5, TA = 6, A = 7, E = 8,
    ACUTE = 9, HALANT = 10, I_MATRA = 11, AA_MATRA = 12, U_MATRA = 13, E_MATRA = 14,
    ANUSVARA = 15, NUKTA = 16, ZWJ = 17, ZWNJ = 18, KA_NUKTA = 19, REPH = 20, YA_SUB = 21,
    KA_HALF = 22, KA_VIRAMA = 23, RA_VIRAMA = 24, KI = 25, KA_AA = 26, KA_U = 27,
    KA_REPH = 28
};

#define MAX_G 64

static fdk_font *font;

/* the built-in shaper against the expectation and against HarfBuzz */
static void expect(const char *text, const char *what, const want *w, size_t n)
{
    fdk_shaped_glyph g[MAX_G], r[MAX_G];
    fdk_set_shaper(FDK_SHAPER_BUILTIN);
    size_t ng = fdk_font_shape(font, text, -1, g, MAX_G, 0);
    fdk_set_shaper(FDK_SHAPER_AUTO);
    CHECK(ng == n, "%s: %zu glyphs (got %zu)", what, n, ng);
    for (size_t i = 0; i < n && i < ng; i++) {
        CHECK(g[i].gid == w[i].gid, "%s glyph %zu: %u (want %u)", what, i, g[i].gid, w[i].gid);
        CHECK(g[i].cluster == w[i].cluster, "%s glyph %zu: cluster %u (want %u)", what, i,
              g[i].cluster, w[i].cluster);
        CHECK(g[i].x_advance == w[i].adv, "%s glyph %zu: advance %d (want %d)", what, i,
              g[i].x_advance, w[i].adv);
        CHECK(g[i].x_offset == w[i].x && g[i].y_offset == w[i].y,
              "%s glyph %zu: offset (%d, %d) (want (%d, %d))", what, i, g[i].x_offset,
              g[i].y_offset, w[i].x, w[i].y);
    }
    int nr = hbref_shape(FDK_INDIC_FIXTURE, 0, 20, text, "", NULL, 0, false, r, MAX_G);
    if (nr < 0)
        return; /* no reference library on this machine */
    CHECK((size_t)nr == ng, "%s: %zu glyphs against HarfBuzz's %d", what, ng, nr);
    for (size_t i = 0; (int)i < nr && i < ng; i++) {
        CHECK(g[i].gid == r[i].gid, "%s glyph %zu: %u against HarfBuzz's %u", what, i, g[i].gid,
              r[i].gid);
        CHECK(g[i].cluster == r[i].cluster, "%s glyph %zu: cluster %u against HarfBuzz's %u", what,
              i, g[i].cluster, r[i].cluster);
        CHECK(g[i].x_advance == r[i].x_advance, "%s glyph %zu: advance %d against HarfBuzz's %d",
              what, i, g[i].x_advance, r[i].x_advance);
        CHECK(g[i].x_offset == r[i].x_offset && g[i].y_offset == r[i].y_offset,
              "%s glyph %zu: offset (%d, %d) against HarfBuzz's (%d, %d)", what, i, g[i].x_offset,
              g[i].y_offset, r[i].x_offset, r[i].y_offset);
    }
}

int main(void)
{
    font = fdk_font_load(FDK_INDIC_FIXTURE, 0, 20);
    if (!font) {
        printf("indic_regression: FAIL %s does not load\n", FDK_INDIC_FIXTURE);
        return 1;
    }

    /* the glyphs the cmap maps, before any shaping */
    expect("क", "ka", (want[]){ G(KA, 0, 768) }, 1);
    expect("e", "e", (want[]){ G(E, 0, 640) }, 1);

    /* the pre-base matra before its base: the 'pres' ligature keyed on
     * (i matra, ka) forms only once the matra has moved */
    expect("कि", "ka + i", (want[]){ G(KI, 0, 768) }, 1);
    expect("ति", "ta + i", (want[]){ G(I_MATRA, 0, 0), G(TA, 0, 768) }, 2);

    /* the reph after the consonant, attached above it; the chaining
     * context (ka, reph) forms ka_reph through its recursion */
    expect("र्क", "ra + halant + ka",
           (want[]){ G(KA_REPH, 0, 768), O(REPH, 0, 0, -384, 960) }, 2);
    expect("र्कि", "ra + halant + ki", (want[]){ G(KI, 0, 768), G(REPH, 0, 0) }, 2);

    /* the below-base and the half forms */
    expect("क्य", "ka + halant + ya", (want[]){ G(KA, 0, 768), G(YA_SUB, 0, 0) }, 2);
    expect("क्त", "ka + halant + ta", (want[]){ G(KA_HALF, 0, 512), G(TA, 6, 768) }, 2);

    /* the explicit halant before a ZWNJ; the ZWJ forms */
    expect("क्\xe2\x80\x8c", "ka + halant + ZWNJ",
           (want[]){ G(KA, 0, 768), G(HALANT, 0, 0), G(SPACE, 6, 0) }, 3);
    expect("क्\xe2\x80\x8d", "ka + halant + ZWJ", (want[]){ G(KA_VIRAMA, 0, 640) }, 1);
    expect("र्\xe2\x80\x8d", "ra + halant + ZWJ", (want[]){ G(RA_VIRAMA, 0, 640) }, 1);

    /* nukta */
    expect("क़", "ka + nukta", (want[]){ G(KA_NUKTA, 0, 768) }, 1);

    /* broken clusters: the dotted circle (after the pre-base matra) */
    expect("ि", "i matra alone", (want[]){ G(I_MATRA, 0, 0), G(DOTTED_CIRCLE, 0, 768) }, 2);
    expect("्", "halant alone", (want[]){ G(DOTTED_CIRCLE, 0, 768), G(HALANT, 0, 0) }, 2);
    expect("़", "nukta alone", (want[]){ G(DOTTED_CIRCLE, 0, 768), G(NUKTA, 0, 0) }, 2);

    /* the vowel constraint: a + e is a + dotted circle + e */
    expect("अ\xe0\xa5\x86", "a + short e",
           (want[]){ G(A, 0, 768), G(DOTTED_CIRCLE, 0, 768), G(E_MATRA, 0, 384) }, 3);

    /* the mark filtering set: the aa matra is in the set its lookup
     * names (the ligature forms); the u matra is not in the set of its
     * lookup (no ligature: it attaches under ka instead) */
    expect("का", "ka + aa", (want[]){ G(KA_AA, 0, 1024) }, 1);
    expect("कु", "ka + u", (want[]){ G(KA, 0, 768), O(U_MATRA, 0, 0, -384, 128) }, 2);

    /* an ignore-marks lookup skips the vowel sign and finds no pair */
    expect("या", "ya + aa", (want[]){ G(YA, 0, 768), G(AA_MATRA, 0, 384) }, 2);

    /* the kern pair reaches across the ZWJ (ka + aa is -100 units) */
    expect("क\xe2\x80\x8dा", "ka + ZWJ + aa",
           (want[]){ G(KA, 0, 640), G(SPACE, 0, 0), G(AA_MATRA, 0, 384) }, 3);

    /* a mark without a positioning rule stays at the pen */
    expect("कं", "ka + anusvara", (want[]){ G(KA, 0, 768), G(ANUSVARA, 0, 0) }, 2);

    /* two syllables: the space keeps its own cluster and advance */
    expect("कि कि", "ki space ki",
           (want[]){ G(KI, 0, 768), G(SPACE, 6, 384), G(KI, 7, 768) }, 3);

    /* Latin on the same font: the composed character the font lacks is
     * decomposed; one whose parts the font lacks too stays one .notdef */
    expect("\xc3\xa9", "e + acute", (want[]){ G(E, 0, 640), G(ACUTE, 0, 0) }, 2);
    expect("ế", "e with circumflex and acute", (want[]){ G(NOTDEF, 0, 768) }, 1);

    fdk_font_destroy(font);
    if (!fails)
        printf("indic_regression: OK%s\n", hbref_available() ? " (and HarfBuzz agrees)" : "");
    return fails ? 1 : 0;
}

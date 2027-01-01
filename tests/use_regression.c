/* use_regression.c — the shapers beyond the Indic one, against
 * expectations that need no reference font: the Hangul syllables and
 * tone marks, the Arabic joining inside the USE shaper (Sogdian), the
 * Mongolian free variation selectors, the Khudawadi vowel constraint,
 * the USE shaper's early mark zeroing (Sundanese), the Hebrew mark
 * order and presentation forms, the combining grapheme joiner, the
 * right-to-left mark propagation (Arabic), the Syriac alaph and dalath
 * rish forms, the Syriac stretch and the Arabic fallback through the
 * presentation forms. The fonts are tests/gen_use_font.py's and
 * tests/gen_arabic_fallback_font.py's; the glyph ids are their
 * order. */
#include "fdk/fdk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_USE_FIXTURE
#define FDK_USE_FIXTURE "build/use.ttf"
#endif
#define USE_FONT FDK_USE_FIXTURE
#ifndef FDK_FALLBACK_FIXTURE
#define FDK_FALLBACK_FIXTURE "build/fallback.ttf"
#endif

/* the glyph order of the fixture */
/* the glyph order of the fallback font */
enum {
    FB_NOTDEF, FB_SPACE, FB_ALEF, FB_BEH, FB_LAM, FB_SHADDA, FB_FATHA,
    FB_ALEF_ISOL, FB_ALEF_FINA, FB_BEH_ISOL, FB_BEH_FINAM, FB_BEH_INIT, FB_BEH_MEDI,
    FB_LAM_ISOL, FB_LAM_FINA, FB_LAM_INIT, FB_LAM_MEDI, FB_LAM_ALEF_ISOL, FB_LAM_ALEF_FINAM,
    FB_SHADDA_FATHA
};

enum {
    G_NOTDEF, G_SPACE, G_CIRCLE,
    G_L, G_V, G_T, G_TX, G_L_LJMO, G_V_VJMO, G_T_TJMO, G_TX_TJMO, G_S, G_ST,
    G_TONE_WIDE, G_TONE_ZERO,
    G_SG_ALEPH, G_SG_BETH, G_SG_DOT, G_SG_ALEPH_INIT, G_SG_ALEPH_FINA, G_SG_ALEPH_ISOL,
    G_SG_BETH_INIT, G_SG_BETH_FINA, G_SG_BETH_ISOL,
    G_MO_A, G_FVS1, G_MVS, G_MO_A_FVS, G_MO_A_MVS,
    G_KH_A, G_KH_I,
    G_SU_NGA, G_SU_PAMINGKAL,
    G_H_ALEF, G_H_QAMATS, G_SHEVA, G_H_METEG,
    G_BEH, G_BEH_INIT, G_BEH_FINAM, G_BEH_ISOL, G_FATHA, G_CGJ,
    G_SY_GAMAL, G_SY_ALAPH, G_SY_DALATH,
    G_SY_GAMAL_INIT, G_SY_GAMAL_MEDI, G_SY_GAMAL_FINAM, G_SY_GAMAL_ISOL,
    G_SY_ALAPH_FINAM, G_SY_ALAPH_FIN2, G_SY_ALAPH_FIN3, G_SY_ALAPH_MED2, G_SY_ALAPH_ISOL,
    G_SY_DALATH_FINAM, G_SY_DALATH_ISOL,
    G_SY_STCH, G_TILE_F, G_TILE_R,
    G_H_SHIN, G_H_DAGESH, G_H_SHIN_DOT, G_H_ALEF_DAGESH, G_H_SHIN_DAGESH, G_H_SHIN_DAGESH_DOT
};

static int fails = 0;
static fdk_font *font;

/* shape `text` with the built-in shaper; the glyph count (-1 when it
 * does not fit) */
static int shape(const char *text, fdk_shaped_glyph *out, int max)
{
    fdk_set_shaper(FDK_SHAPER_BUILTIN);
    int n = (int)fdk_font_shape(font, text, -1, out, (size_t)max, 0);
    fdk_set_shaper(FDK_SHAPER_AUTO);
    return n;
}

/* the glyphs the text shapes to: their ids (and clusters, when the
 * text has more than one character) */
static void expect(const char *what, const char *text, const unsigned *gids, int n)
{
    fdk_shaped_glyph g[64];
    int count = shape(text, g, 64);
    if (count != n) {
        printf("  %s: %d glyphs, expected %d\n", what, count, n);
        fails++;
        return;
    }
    for (int i = 0; i < n; i++) {
        if (g[i].gid != gids[i]) {
            printf("  %s: glyph %d is %u, expected %u\n", what, i, g[i].gid, gids[i]);
            fails++;
            return;
        }
    }
}

static void expect_one(const char *what, const char *text, unsigned gid)
{
    expect(what, text, &gid, 1);
}

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("  %s: failed\n", what);
        fails++;
    }
}

/* Like the other shaping regressions, this one needs no session: the
 * fonts load and shape without fdk_init (no display), so the suite's
 * display-free run (make regressions) can start it. */
int main(void)
{
    font = fdk_font_load(USE_FONT, 0, 20);
    if (!font) {
        printf("use_regression: cannot load " USE_FONT ": %s\n", fdk_last_error());
        return 1;
    }
    fdk_shaped_glyph g[64];

    /* Hangul: the jamo compose to the syllable the font has, a
     * syllable takes the combining final after it, a final outside
     * the composing range leaves the syllable as jamo for the ljmo,
     * vjmo and tjmo features, and the jamo share one cluster */
    expect_one("hangul L V T", "\xE1\x84\x80\xE1\x85\xA1\xE1\x86\xA8", G_ST);
    expect_one("hangul L V", "\xE1\x84\x80\xE1\x85\xA1", G_S);
    expect_one("hangul S + combining T", "\xEA\xB0\x80\xE1\x86\xA8", G_ST);
    {
        unsigned jamo[] = { G_L_LJMO, G_V_VJMO, G_TX_TJMO };
        expect("hangul L V + extended T", "\xE1\x84\x80\xE1\x85\xA1\xED\x9F\x8B", jamo, 3);
        int n = shape("\xE1\x84\x80\xE1\x85\xA1\xED\x9F\x8B", g, 64);
        check("hangul jamo share a cluster", n == 3 && g[0].cluster == 0 && g[1].cluster == 0 &&
                                                     g[2].cluster == 0);
    }
    {
        /* the tone mark with a width moves before the syllable it
         * follows; a lone one gets a dotted circle after it (before
         * it, when it has no width) */
        unsigned moved[] = { G_TONE_WIDE, G_S };
        expect("hangul tone after a syllable", "\xEA\xB0\x80\xE3\x80\xAE", moved, 2);
        int n = shape("\xEA\xB0\x80\xE3\x80\xAE", g, 64);
        check("hangul tone shares the syllable's cluster", n == 2 && g[0].cluster == 0 && g[1].cluster == 0);
        unsigned lone[] = { G_SPACE, G_TONE_WIDE, G_CIRCLE };
        expect("hangul lone tone", " \xE3\x80\xAE", lone, 3);
        unsigned zero[] = { G_SPACE, G_CIRCLE, G_TONE_ZERO };
        expect("hangul lone zero-width tone", " \xE3\x80\xAF", zero, 3);
        n = shape(" \xE3\x80\xAF", g, 64);
        check("hangul the dotted circle and the tone share a cluster", n == 3 && g[1].cluster == 1 &&
                                                                           g[2].cluster == 1);
    }

    /* Sogdian joins as the Arabic letters do: the forms come from the
     * script's isol, fina and init features, and a mark between two
     * letters does not stop them from joining */
    {
        unsigned joined[] = { G_SG_ALEPH_INIT, G_SG_BETH_FINA };
        expect("sogdian aleph beth", "\xF0\x90\xBC\xB0\xF0\x90\xBC\xB1", joined, 2);
        unsigned apart[] = { G_SG_ALEPH_ISOL, G_SPACE, G_SG_BETH_ISOL };
        expect("sogdian aleph space beth", "\xF0\x90\xBC\xB0 \xF0\x90\xBC\xB1", apart, 3);
        unsigned with_dot[] = { G_SG_ALEPH_INIT, G_SG_DOT, G_SG_BETH_FINA };
        expect("sogdian with a mark between", "\xF0\x90\xBC\xB0\xF0\x90\xBD\x86\xF0\x90\xBC\xB1",
               with_dot, 3);
    }

    /* Mongolian: the free variation selector and the vowel separator
     * take the ligature rlig forms with the letter before them, and
     * one that stands alone is the space glyph without a width */
    expect_one("mongolian a + FVS1", "\xE1\xA0\xA0\xE1\xA0\x8B", G_MO_A_FVS);
    expect_one("mongolian a + MVS", "\xE1\xA0\xA0\xE1\xA0\x8E", G_MO_A_MVS);
    {
        int n = shape("\xE1\xA0\x8B", g, 64);
        check("mongolian lone FVS1", n == 1 && g[0].gid == G_SPACE && g[0].x_advance == 0);
    }

    /* Khudawadi: the vowel sign i after the letter a is invalid; a
     * dotted circle goes between them */
    {
        unsigned constrained[] = { G_KH_A, G_CIRCLE, G_KH_I };
        expect("khudawadi a + i", "\xF0\x91\x8A\xB0\xF0\x91\x8B\xA0", constrained, 3);
    }

    /* the USE shaper zeroes the marks' advances before positioning: a
     * mark by GDEF with a width of its own takes none */
    {
        unsigned marks[] = { G_SU_NGA, G_SU_PAMINGKAL };
        expect("sundanese nga + pamingkal", "\xE1\xAE\x8D\xE1\xAE\xA1", marks, 2);
        int n = shape("\xE1\xAE\x8D\xE1\xAE\xA1", g, 64);
        check("sundanese pamingkal has no advance", n == 2 && g[1].x_advance == 0 && g[0].x_advance > 0);
    }

    /* Hebrew: a patach or qamats, a sheva, then a meteg read with the
     * sheva after the meteg */
    {
        unsigned order[] = { G_H_ALEF, G_H_QAMATS, G_H_METEG, G_SHEVA };
        expect("hebrew qamats sheva meteg", "\xD7\x90\xD6\xB8\xD6\xB0\xD6\xBD", order, 4);
        /* without the meteg the sheva stays after the qamats */
        unsigned plain[] = { G_H_ALEF, G_H_QAMATS, G_SHEVA };
        expect("hebrew qamats sheva", "\xD7\x90\xD6\xB8\xD6\xB0", plain, 3);
        /* without mark positioning for the script (the font has none
         * under hebr) the letters compose with the dagesh to the
         * presentation forms the font has, one step at a time: the shin
         * dot sorts before the dagesh, so the shin takes the dagesh and
         * the dot stays a mark, which the fallback positioner puts
         * over the right edge of the letter */
        expect_one("hebrew alef dagesh", "\xD7\x90\xD6\xBC", G_H_ALEF_DAGESH);
        unsigned dotted[] = { G_H_SHIN_DAGESH, G_H_SHIN_DOT };
        expect("hebrew shin dagesh shin dot", "\xD7\xA9\xD6\xBC\xD7\x81", dotted, 2);
        int n = shape("\xD7\xA9\xD6\xBC\xD7\x81", g, 64);
        check("hebrew the shin dot over the letter", n == 2 && g[1].x_offset == 576 &&
                                                         g[1].y_offset == -24 && g[1].x_advance == 0);
        unsigned apart[] = { G_H_ALEF, G_SHEVA };
        expect("hebrew alef sheva stays", "\xD7\x90\xD6\xB0", apart, 2);
        /* the sheva goes below the alef, centred, a sixteenth of the em
         * under it */
        n = shape("\xD7\x90\xD6\xB0", g, 64);
        check("hebrew sheva below the alef", n == 2 && g[1].x_offset == 192 &&
                                               g[1].y_offset == -1296 && g[1].x_advance == 0);
    }

    /* Arabic: the combining grapheme joiner is transparent to the
     * joining (the letters join across it), and a mark's offset does
     * not take its base's advance off (the run is right to left) */
    {
        unsigned joined[] = { G_BEH_INIT, G_SPACE, G_BEH_FINAM };
        expect("arabic beh cgj beh", "\xD8\xA8\xCD\x8F\xD8\xA8", joined, 3);
        int n = shape("\xD8\xA8\xD9\x8E", g, 64);
        /* fatha attaches 100 units right of where it would be */
        check("arabic fatha offset", n == 2 && g[0].gid == G_BEH_ISOL && g[1].gid == G_FATHA &&
                                      g[1].x_offset == 128 && g[1].x_advance == 0);
    }

    /* Syriac: an alaph between joining letters takes med2 and the
     * letter after it stays isolated; after a dalath rish it takes
     * fin3 while the dalath rish stays isolated */
    {
        unsigned medial[] = { G_SY_GAMAL_INIT, G_SY_ALAPH_MED2, G_SY_GAMAL_ISOL };
        expect("syriac gamal alaph gamal", "\xDC\x92\xDC\x90\xDC\x92", medial, 3);
        unsigned after_dalath[] = { G_SY_DALATH_ISOL, G_SY_ALAPH_FIN3 };
        expect("syriac dalath rish alaph", "\xDC\x95\xDC\x90", after_dalath, 2);
    }

    /* Syriac: the 'stch' feature multiplies the abbreviation mark into
     * tiles, which the shaper spreads over the word after it: the fixed
     * ones at the ends, the repeating ones copied to fill the width
     * (one copy more, squeezed, when that fits better), none keeping an
     * advance; a word that leaves no width keeps the tiles as they came;
     * the copies stay within the capacity the caller gives */
    {
        unsigned tiles[] = { G_TILE_F, G_TILE_R, G_TILE_R, G_TILE_R, G_TILE_R, G_TILE_F, G_TILE_R,
                             G_TILE_R, G_TILE_R, G_TILE_R, G_TILE_F, G_SY_GAMAL_INIT, G_SY_ALAPH_FINAM };
        expect("syriac stretch over a word", "\xDC\x8F\xDC\x92\xDC\x90", tiles, 13);
        static const int spread[] = { -256, -371, -461, -551, -641, -897, -1012, -1102, -1192,
                                      -1282, -1538 };
        int n = shape("\xDC\x8F\xDC\x92\xDC\x90", g, 64);
        bool ok = n == 13;
        for (int i = 0; ok && i < 11; i++)
            ok = g[i].gid == tiles[i] && g[i].x_offset == spread[i] && g[i].x_advance == 0 &&
                 g[i].cluster == 0;
        check("syriac the tiles take no advance and cover the word", ok);
        check("syriac the word after the tiles is placed as usual",
              n == 13 && g[11].x_offset == 0 && g[11].x_advance == 768 && g[11].cluster == 2 &&
                  g[12].x_offset == 0 && g[12].x_advance == 768 && g[12].cluster == 4);
        unsigned lone[] = { G_TILE_F, G_TILE_R, G_TILE_F, G_TILE_R, G_TILE_F, G_SY_GAMAL_ISOL };
        expect("syriac stretch over one letter", "\xDC\x8F\xDC\x92", lone, 6);
        n = shape("\xDC\x8F\xDC\x92", g, 64);
        check("syriac the tiles of a width that is taken",
              n == 6 && g[0].x_offset == -256 && g[1].x_offset == -371 && g[2].x_offset == -627 &&
                  g[3].x_offset == -742 && g[4].x_offset == -998 && g[5].x_advance == 768);
        n = shape("\xDC\x8F\xDC\x92\xDC\x90", g, 11);
        check("syriac stretch within the capacity (copies of one tile)", n == 10);
        n = shape("\xDC\x8F\xDC\x92\xDC\x90", g, 9);
        check("syriac stretch within the capacity (no copy)", n == 7);
    }

    /* the Arabic fallback: a font without the joining features shapes
     * through the presentation forms its cmap has — the letters take
     * their forms, lam with alef ligates, shadda with fatha does (the
     * font of tests/gen_arabic_fallback_font.py) */
    {
        fdk_font *plain = fdk_font_load(FDK_FALLBACK_FIXTURE, 0, 20);
        if (!plain) {
            printf("  arabic fallback: cannot load " FDK_FALLBACK_FIXTURE ": %s\n", fdk_last_error());
            fails++;
        } else {
            fdk_font *complex = font;
            font = plain;
            unsigned lam_alef[] = { FB_LAM_ALEF_ISOL };
            expect("arabic fallback lam alef", "\xD9\x84\xD8\xA7", lam_alef, 1);
            int n = shape("\xD9\x84\xD8\xA7", g, 64);
            check("arabic fallback lam alef shares a cluster", n == 1 && g[0].cluster == 0);
            unsigned word[] = { FB_ALEF_ISOL, FB_BEH_INIT, FB_ALEF_FINA };
            expect("arabic fallback letters", "\xD8\xA7\xD8\xA8\xD8\xA7", word, 3);
            unsigned joined[] = { FB_BEH_INIT, FB_BEH_FINAM };
            expect("arabic fallback beh beh", "\xD8\xA8\xD8\xA8", joined, 2);
            unsigned marks[] = { FB_BEH_ISOL, FB_SHADDA_FATHA };
            expect("arabic fallback shadda with fatha", "\xD8\xA8\xD9\x91\xD9\x8E", marks, 2);
            n = shape("\xD8\xA8\xD9\x91\xD9\x8E", g, 64);
            check("arabic fallback the ligature of the marks over the letter",
                  n == 2 && g[1].x_offset == 192 && g[1].y_offset == -24 && g[1].x_advance == 0);
            unsigned ligature_final[] = { FB_LAM_INIT, FB_LAM_ALEF_FINAM };
            expect("arabic fallback lam alef final", "\xD9\x84\xD9\x84\xD8\xA7", ligature_final, 2);
            fdk_font_destroy(plain);
            font = complex;
        }
    }

    fdk_font_destroy(font);
    printf("use_regression: %s\n", fails ? "FAILED" : "all checks passed");
    return fails ? 1 : 0;
}

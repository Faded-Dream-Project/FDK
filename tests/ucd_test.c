/*
 * FDK test — Unicode tables and the base-LTR reorder (test-only tool).
 * Known values only: no Python, no libc locale tables, no ICU.
 *
 * Usage: ucd_test
 * Exit 0 = every check passed.
 */
#include <stdio.h>
#include <string.h>

#include "fdk/fdk_unicode.h"

static int fails = 0;

static void check(const char *name, bool ok)
{
    if (!ok) {
        fails++;
        printf("FAIL %s\n", name);
    }
}

int main(void)
{
    check("unicode version is 15.0.0", fdk_ucd_version() == 0x1500);

    /* simple case mapping: ASCII, Latin-1, Greek, Cyrillic */
    check("upper a", fdk_utf8_upper('a') == 'A');
    check("upper A", fdk_utf8_upper('A') == 'A');
    check("lower Z", fdk_utf8_lower('Z') == 'z');
    check("upper sharp s -> SS is NOT simple (1:1 keeps it)",
          fdk_utf8_upper(0x00DF) == 0x00DF);
    check("upper a-grave", fdk_utf8_upper(0x00E0) == 0x00C0);
    check("lower A-grave", fdk_utf8_lower(0x00C0) == 0x00E0);
    check("upper alpha", fdk_utf8_upper(0x03B1) == 0x0391);
    check("lower omega", fdk_utf8_lower(0x03A9) == 0x03C9);
    check("upper cyrillic a", fdk_utf8_upper(0x0430) == 0x0410);
    check("upper hebrew alef (caseless script)", fdk_utf8_upper(0x05D0) == 0x05D0);

    /* bidi classes: Hebrew R, Arabic AL, Latin/numbers neither */
    check("hebrew alef is RTL", fdk_utf8_is_rtl(0x05D0));
    check("arabic alef is RTL", fdk_utf8_is_rtl(0x0627));
    check("arabic presentation form is RTL", fdk_utf8_is_rtl(0xFB4F));
    check("latin a is not RTL", !fdk_utf8_is_rtl('a'));
    check("digit 7 is not RTL", !fdk_utf8_is_rtl('7'));
    check("CJK is not RTL", !fdk_utf8_is_rtl(0x4E2D));

    /* East Asian width */
    check("CJK ideograph is wide", fdk_utf8_width(0x4E2D) == 2);
    check("hiragana is wide", fdk_utf8_width(0x3042) == 2);
    check("fullwidth A is wide", fdk_utf8_width(0xFF21) == 2);
    check("latin a is narrow", fdk_utf8_width('a') == 1);
    check("hebrew alef is narrow", fdk_utf8_width(0x05D0) == 1);

    /* UTF-8 decode: well-formed and malformed */
    const char *heb = "\xD7\xA9"; /* U+05E9 shin */
    size_t i = 0;
    check("utf8 decodes 2-byte", fdk_utf8_next(heb, &i) == 0x05E9 && i == 2);
    const char *cjk = "\xE4\xB8\xAD"; /* U+4E2D */
    i = 0;
    check("utf8 decodes 3-byte", fdk_utf8_next(cjk, &i) == 0x4E2D && i == 3);
    const char *emoji = "\xF0\x9F\x98\x80"; /* U+1F600 */
    i = 0;
    check("utf8 decodes 4-byte", fdk_utf8_next(emoji, &i) == 0x1F600
                               && i == 4);
    const char *bad = "\xFF";
    i = 0;
    check("utf8 malformed -> replacement, advances",
          fdk_utf8_next(bad, &i) == 0xFFFD && i == 1);

    /* grapheme: base + combining mark is one cluster */
    const char *cluster = "a\xCC\x81"; /* a + U+0301 combining acute */
    i = 0;
    check("grapheme: base first", fdk_utf8_grapheme_next(cluster, &i) == 'a');
    check("grapheme: mark attached, whole cluster consumed", i == 3);

    /* base-LTR reorder: Hebrew words read right-to-left in place */
    /* logical: "abc" + "שלום" + "def" */
    const char *mixed = "abc" "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D" "def";
    /* visual: the Hebrew letters reversed (shalom written right to
     * left), Latin untouched */
    const char *want = "abc" "\xD7\x9D\xD7\x95\xD7\x9C\xD7\xA9" "def";
    char out[64];
    size_t n = fdk_bidi_reorder(mixed, out, sizeof(out));
    check("reorder: hebrew reversed in place", n == strlen(mixed)
                                               && strcmp(out, want) == 0);

    /* combining marks stay attached to their (reversed) base */
    /* logical: "x" + "ש" + U+05B9 (Hebrew point) + "y" */
    const char *nikkud = "x" "\xD7\xA9" "\xD6\xB9" "y";
    /* visual: the shin+point cluster moves as one unit */
    const char *want2 = "x" "\xD7\xA9" "\xD6\xB9" "y";
    n = fdk_bidi_reorder(nikkud, out, sizeof(out));
    check("reorder: single RTL cluster unchanged", n == strlen(nikkud)
                                                     && strcmp(out, want2) == 0);

    /* two RTL words: each reversed, both in logical word order */
    const char *two = "\xD7\xA9" "\xD7\x9C"; /* ש ל */
    const char *want3 = "\xD7\x9C" "\xD7\xA9"; /* ל ש */
    n = fdk_bidi_reorder(two, out, sizeof(out));
    check("reorder: whole RTL run reversed", n == strlen(two)
                                                && strcmp(out, want3) == 0);

    /* pure Latin: unchanged */
    n = fdk_bidi_reorder("hello", out, sizeof(out));
    check("reorder: LTR unchanged", n == 5 && strcmp(out, "hello") == 0);

    /* paired brackets mirror inside an RTL run, untouched in LTR */
    /* logical: x ש ( ב ) y — the interior paren is between RTL
     * clusters: it joins the run and mirrors; the trailing paren
     * (after the last RTL cluster, before L) stays LTR */
    const char *paren =
        "x" "\xD7\xA9" "(" "\xD7\x91" ")" "y";
    const char *want_paren =
        "x" "\xD7\x91" ")" "\xD7\xA9" ")" "y";
    n = fdk_bidi_reorder(paren, out, sizeof(out));
    check("reorder: brackets mirror in RTL run",
          n == strlen(paren) && strcmp(out, want_paren) == 0);
    n = fdk_bidi_reorder("(a)", out, sizeof(out));
    check("reorder: brackets untouched in LTR",
          n == 3 && strcmp(out, "(a)") == 0);

    /* two Hebrew words with a space: the space is neutral between RTL
     * clusters, so the whole phrase reverses as one run (the words
     * swap order and both read right-to-left) */
    const char *phrase =
        "a" " " "\xD7\xA9\xD7\x9C" " " "\xD7\x91\xD7\x92" " " "b";
    /* logical: a [של] [בג] b -> visual: a [גב reversed: ג then ב...
     * run = ש ל _ ב ג reversed = ג ב _ ל ש] b */
    const char *want_phrase =
        "a" " " "\xD7\x92\xD7\x91" " " "\xD7\x9C\xD7\xA9" " " "b";
    n = fdk_bidi_reorder(phrase, out, sizeof(out));
    check("reorder: neutral space joins RTL words",
          n == strlen(phrase) && strcmp(out, want_phrase) == 0);

    /* Arabic contextual shaping: presentation forms chosen by the
     * joinable neighbours (0628 has all four forms, 0627/0631 only
     * isolated+final; the mandatory lam-alef ligature; tatweel and
     * transparent marks) */
    /* "بت" -> FE91 FE96 */
    n = fdk_shape_arabic("\xD8\xA8\xD8\xAA", out, sizeof(out));
    check("shape: beh-initial + teh-final",
          n == 6 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x91 && (uint8_t)out[3] == 0xEF && (uint8_t)out[4] == 0xBA && (uint8_t)out[5] == 0x96);
    /* "بتب" -> FE91 FE98 FE90 */
    n = fdk_shape_arabic("\xD8\xA8\xD8\xAA\xD8\xA8", out, sizeof(out));
    check("shape: initial + medial + final",
          n == 9 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x91 && (uint8_t)out[3] == 0xEF && (uint8_t)out[4] == 0xBA && (uint8_t)out[5] == 0x98 && (uint8_t)out[6] == 0xEF && (uint8_t)out[7] == 0xBA && (uint8_t)out[8] == 0x90);
    /* "بر" -> FE91 FEAE */
    n = fdk_shape_arabic("\xD8\xA8\xD8\xB1", out, sizeof(out));
    check("shape: reh takes final after beh",
          n == 6 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x91 && (uint8_t)out[3] == 0xEF && (uint8_t)out[4] == 0xBA && (uint8_t)out[5] == 0xAE);
    /* "رب" -> FEAD FE8F */
    n = fdk_shape_arabic("\xD8\xB1\xD8\xA8", out, sizeof(out));
    check("shape: isolated reh + isolated beh",
          n == 6 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0xAD && (uint8_t)out[3] == 0xEF && (uint8_t)out[4] == 0xBA && (uint8_t)out[5] == 0x8F);
    /* "لا" -> FEFB */
    n = fdk_shape_arabic("\xD9\x84\xD8\xA7", out, sizeof(out));
    check("shape: lam-alef ligature isolated",
          n == 3 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xBB && (uint8_t)out[2] == 0xBB);
    /* "بلا" -> FE91 FEFC */
    n = fdk_shape_arabic("\xD8\xA8\xD9\x84\xD8\xA7", out, sizeof(out));
    check("shape: lam-alef ligature final",
          n == 6 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x91 && (uint8_t)out[3] == 0xEF && (uint8_t)out[4] == 0xBB && (uint8_t)out[5] == 0xBC);
    /* "بـت" -> FE91 0640 FE96 */
    n = fdk_shape_arabic("\xD8\xA8\xD9\x80\xD8\xAA", out, sizeof(out));
    check("shape: tatweel joins both sides",
          n == 8 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x91 && (uint8_t)out[3] == 0xD9 && (uint8_t)out[4] == 0x80 && (uint8_t)out[5] == 0xEF && (uint8_t)out[6] == 0xBA && (uint8_t)out[7] == 0x96);
    /* "بَت" -> FE91 064E FE96 */
    n = fdk_shape_arabic("\xD8\xA8\xD9\x8E\xD8\xAA", out, sizeof(out));
    check("shape: marks are transparent",
          n == 8 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x91 && (uint8_t)out[3] == 0xD9 && (uint8_t)out[4] == 0x8E && (uint8_t)out[5] == 0xEF && (uint8_t)out[6] == 0xBA && (uint8_t)out[7] == 0x96);
    /* Latin passes through untouched */
    n = fdk_shape_arabic("a b", out, sizeof(out));
    check("shape: Latin passes through", n == 3 && strcmp(out, "a b") == 0);

    /* Normalization (UAX #15): expectations generated with
     * Python's unicodedata (same UCD 15.0.0) */
    /* nfd: e-acute decomposes: 'é' -> ['0x65', '0x301'] */
    n = fdk_utf8_normalize("\xC3\xA9", out, sizeof(out),
                          FDK_NFD);
    check("nfd: e-acute decomposes",
          n == 3 && (uint8_t)out[0] == 0x65 && (uint8_t)out[1] == 0xCC && (uint8_t)out[2] == 0x81);
    /* nfc: e + acute composes: 'é' -> ['0xe9'] */
    n = fdk_utf8_normalize("\x65\xCC\x81", out, sizeof(out),
                          FDK_NFC);
    check("nfc: e + acute composes",
          n == 2 && (uint8_t)out[0] == 0xC3 && (uint8_t)out[1] == 0xA9);
    /* nfd: angstrom singleton: 'Å' -> ['0x41', '0x30a'] */
    n = fdk_utf8_normalize("\xE2\x84\xAB", out, sizeof(out),
                          FDK_NFD);
    check("nfd: angstrom singleton",
          n == 3 && (uint8_t)out[0] == 0x41 && (uint8_t)out[1] == 0xCC && (uint8_t)out[2] == 0x8A);
    /* nfc: angstrom singleton: 'Å' -> ['0xc5'] */
    n = fdk_utf8_normalize("\xE2\x84\xAB", out, sizeof(out),
                          FDK_NFC);
    check("nfc: angstrom singleton",
          n == 2 && (uint8_t)out[0] == 0xC3 && (uint8_t)out[1] == 0x85);
    /* nfc: hangul L+V: '가' -> ['0xac00'] */
    n = fdk_utf8_normalize("\xE1\x84\x80\xE1\x85\xA1", out, sizeof(out),
                          FDK_NFC);
    check("nfc: hangul L+V",
          n == 3 && (uint8_t)out[0] == 0xEA && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0x80);
    /* nfc: hangul LV+T: '각' -> ['0xac01'] */
    n = fdk_utf8_normalize("\xEA\xB0\x80\xE1\x86\xA8", out, sizeof(out),
                          FDK_NFC);
    check("nfc: hangul LV+T",
          n == 3 && (uint8_t)out[0] == 0xEA && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0x81);
    /* nfd: hangul syllable: '각' -> ['0x1100', '0x1161', '0x11a8'] */
    n = fdk_utf8_normalize("\xEA\xB0\x81", out, sizeof(out),
                          FDK_NFD);
    check("nfd: hangul syllable",
          n == 9 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0x84 && (uint8_t)out[2] == 0x80 && (uint8_t)out[3] == 0xE1 && (uint8_t)out[4] == 0x85 && (uint8_t)out[5] == 0xA1 && (uint8_t)out[6] == 0xE1 && (uint8_t)out[7] == 0x86 && (uint8_t)out[8] == 0xA8);
    /* nfc: compat ligature untouched: 'ﬁ' -> ['0xfb01'] */
    n = fdk_utf8_normalize("\xEF\xAC\x81", out, sizeof(out),
                          FDK_NFC);
    check("nfc: compat ligature untouched",
          n == 3 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xAC && (uint8_t)out[2] == 0x81);
    /* nfd: compat ligature untouched: 'ﬁ' -> ['0xfb01'] */
    n = fdk_utf8_normalize("\xEF\xAC\x81", out, sizeof(out),
                          FDK_NFD);
    check("nfd: compat ligature untouched",
          n == 3 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xAC && (uint8_t)out[2] == 0x81);
    /* nfd: marks reorder: 'ä̖' -> ['0x61', '0x316', '0x308'] */
    n = fdk_utf8_normalize("\x61\xCC\x88\xCC\x96", out, sizeof(out),
                          FDK_NFD);
    check("nfd: marks reorder",
          n == 5 && (uint8_t)out[0] == 0x61 && (uint8_t)out[1] == 0xCC && (uint8_t)out[2] == 0x96 && (uint8_t)out[3] == 0xCC && (uint8_t)out[4] == 0x88);
    /* nfc: blocked composition: 'ཱི' -> ['0xf71', '0xf72'] */
    n = fdk_utf8_normalize("\xE0\xBD\xB3", out, sizeof(out),
                          FDK_NFC);
    check("nfc: blocked composition",
          n == 6 && (uint8_t)out[0] == 0xE0 && (uint8_t)out[1] == 0xBD && (uint8_t)out[2] == 0xB1 && (uint8_t)out[3] == 0xE0 && (uint8_t)out[4] == 0xBD && (uint8_t)out[5] == 0xB2);
    /* nfc: idempotent on composed: 'café' -> ['0x63', '0x61', '0x66', '0xe9'] */
    n = fdk_utf8_normalize("\x63\x61\x66\xC3\xA9", out, sizeof(out),
                          FDK_NFC);
    check("nfc: idempotent on composed",
          n == 5 && (uint8_t)out[0] == 0x63 && (uint8_t)out[1] == 0x61 && (uint8_t)out[2] == 0x66 && (uint8_t)out[3] == 0xC3 && (uint8_t)out[4] == 0xA9);
    /* nfd: devanagari deep expansion: 'ऱ' -> ['0x930', '0x93c'] */
    n = fdk_utf8_normalize("\xE0\xA4\xB1", out, sizeof(out),
                          FDK_NFD);
    check("nfd: devanagari deep expansion",
          n == 6 && (uint8_t)out[0] == 0xE0 && (uint8_t)out[1] == 0xA4 && (uint8_t)out[2] == 0xB0 && (uint8_t)out[3] == 0xE0 && (uint8_t)out[4] == 0xA4 && (uint8_t)out[5] == 0xBC);
    /* nfc: a + diaeresis + acute: 'ä́' -> ['0xe4', '0x301'] */
    n = fdk_utf8_normalize("\x61\xCC\x88\xCC\x81", out, sizeof(out),
                          FDK_NFC);
    check("nfc: a + diaeresis + acute",
          n == 4 && (uint8_t)out[0] == 0xC3 && (uint8_t)out[1] == 0xA4 && (uint8_t)out[2] == 0xCC && (uint8_t)out[3] == 0x81);

    if (fails) {
        printf("ucd_test: %d FAILURES\n", fails);
        return 1;
    }
    printf("ucd_test: all Unicode checks passed\n");
    return 0;
}

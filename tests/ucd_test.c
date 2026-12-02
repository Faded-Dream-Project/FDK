/*
 * FDK test — Unicode tables and the base-LTR line reorder (test-only
 * tool; the full UAX #9 suite is tests/bidi_test.c).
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

    /* paired brackets around RTL text (UAX #9 N0): the pair takes the
     * direction of the strong type before it when the inside is
     * opposite, so the brackets enclose the RTL run the right way
     * round: logical x ש ( ב ) y reads x ( ב ) ש y */
    const char *paren =
        "x" "\xD7\xA9" "(" "\xD7\x91" ")" "y";
    const char *want_paren =
        "x(" "\xD7\x91" ")" "\xD7\xA9" "y";
    n = fdk_bidi_reorder(paren, out, sizeof(out));
    check("reorder: bracket pair takes the RTL context (N0)",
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

    /* String case conversion: upper/lower expectations from
     * Python's str.upper()/lower() (full mappings +
     * Final_Sigma); title from my documented per-word rule;
     * Turkish hand-derived */
    n = fdk_utf8_case("\x73\x74\x72\x61\x73\x73\x65\x20\xC3\x9F", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'strasse ß' upper",
          n == 10 && (uint8_t)out[0] == 0x53 && (uint8_t)out[1] == 0x54 && (uint8_t)out[2] == 0x52 && (uint8_t)out[3] == 0x41 && (uint8_t)out[4] == 0x53 && (uint8_t)out[5] == 0x53 && (uint8_t)out[6] == 0x45 && (uint8_t)out[7] == 0x20 && (uint8_t)out[8] == 0x53 && (uint8_t)out[9] == 0x53);
    n = fdk_utf8_case("\x63\x61\x66\xC3\xA9", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'café' upper",
          n == 5 && (uint8_t)out[0] == 0x43 && (uint8_t)out[1] == 0x41 && (uint8_t)out[2] == 0x46 && (uint8_t)out[3] == 0xC3 && (uint8_t)out[4] == 0x89);
    n = fdk_utf8_case("\xC4\xB1\x73\x74\x61\x6E\x62\x75\x6C\x20\x61\x7A\xC4\xB1", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ıstanbul azı' upper",
          n == 12 && (uint8_t)out[0] == 0x49 && (uint8_t)out[1] == 0x53 && (uint8_t)out[2] == 0x54 && (uint8_t)out[3] == 0x41 && (uint8_t)out[4] == 0x4E && (uint8_t)out[5] == 0x42 && (uint8_t)out[6] == 0x55 && (uint8_t)out[7] == 0x4C && (uint8_t)out[8] == 0x20 && (uint8_t)out[9] == 0x41 && (uint8_t)out[10] == 0x5A && (uint8_t)out[11] == 0x49);
    n = fdk_utf8_case("\xCE\x9F\xCE\x94\xCE\x9F\xCE\xA3", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ΟΔΟΣ' lower",
          n == 8 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xBF && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0xB4 && (uint8_t)out[4] == 0xCE && (uint8_t)out[5] == 0xBF && (uint8_t)out[6] == 0xCF && (uint8_t)out[7] == 0x82);
    n = fdk_utf8_case("\xCE\xA3\xCE\x91\xCE\xA3", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ΣΑΣ' lower",
          n == 6 && (uint8_t)out[0] == 0xCF && (uint8_t)out[1] == 0x83 && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0xB1 && (uint8_t)out[4] == 0xCF && (uint8_t)out[5] == 0x82);
    n = fdk_utf8_case("\xCF\x83\xCE\xB1\xCF\x83", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'σασ' upper",
          n == 6 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xA3 && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0x91 && (uint8_t)out[4] == 0xCE && (uint8_t)out[5] == 0xA3);
    n = fdk_utf8_case("\xCE\x91\xCE\xA3\xCC\x81", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ΑΣ́' lower",
          n == 6 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xB1 && (uint8_t)out[2] == 0xCF && (uint8_t)out[3] == 0x82 && (uint8_t)out[4] == 0xCC && (uint8_t)out[5] == 0x81);
    n = fdk_utf8_case("\xCE\x91\xCE\xA3\xCC\x81\xCE\x92", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ΑΣ́Β' lower",
          n == 8 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xB1 && (uint8_t)out[2] == 0xCF && (uint8_t)out[3] == 0x83 && (uint8_t)out[4] == 0xCC && (uint8_t)out[5] == 0x81 && (uint8_t)out[6] == 0xCE && (uint8_t)out[7] == 0xB2);
    n = fdk_utf8_case("\x68\x65\x6C\x6C\x6F\x20\x77\x4F\x52\x4C\x44\x20\x6F\xCC\x81\x72\xC3\xA1\x6E", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'hello wORLD órán' title",
          n == 19 && (uint8_t)out[0] == 0x48 && (uint8_t)out[1] == 0x65 && (uint8_t)out[2] == 0x6C && (uint8_t)out[3] == 0x6C && (uint8_t)out[4] == 0x6F && (uint8_t)out[5] == 0x20 && (uint8_t)out[6] == 0x57 && (uint8_t)out[7] == 0x6F && (uint8_t)out[8] == 0x72 && (uint8_t)out[9] == 0x6C && (uint8_t)out[10] == 0x64 && (uint8_t)out[11] == 0x20 && (uint8_t)out[12] == 0x4F && (uint8_t)out[13] == 0xCC && (uint8_t)out[14] == 0x81 && (uint8_t)out[15] == 0x72 && (uint8_t)out[16] == 0xC3 && (uint8_t)out[17] == 0xA1 && (uint8_t)out[18] == 0x6E);
    n = fdk_utf8_case("\xC4\x9F\xC4\xB1\x7A\xC4\xB1\x72", out, sizeof(out),
                     FDK_CASE_UPPER | FDK_CASE_TURKISH);
    check("case: 'ğızır' upper turkish",
          n == 6 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0x9E && (uint8_t)out[2] == 0x49 && (uint8_t)out[3] == 0x5A && (uint8_t)out[4] == 0x49 && (uint8_t)out[5] == 0x52);
    n = fdk_utf8_case("\x69\x67\x64\x69\x72", out, sizeof(out),
                     FDK_CASE_UPPER | FDK_CASE_TURKISH);
    check("case: 'igdir' upper turkish",
          n == 7 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0x47 && (uint8_t)out[3] == 0x44 && (uint8_t)out[4] == 0xC4 && (uint8_t)out[5] == 0xB0 && (uint8_t)out[6] == 0x52);
    n = fdk_utf8_case("\x49\xC4\xB0\x4B", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'IİK' lower turkish",
          n == 6 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB1 && (uint8_t)out[2] == 0x69 && (uint8_t)out[3] == 0xCC && (uint8_t)out[4] == 0x87 && (uint8_t)out[5] == 0x6B);
    n = fdk_utf8_case("\xC4\xB1\x69", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: 'ıi' title turkish",
          n == 2 && (uint8_t)out[0] == 0x49 && (uint8_t)out[1] == 0x69);
    n = fdk_utf8_case("\xE1\xBC\x88\xCD\x85\x20\xCF\x82", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ᾈ ς' upper",
          n == 8 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xBC && (uint8_t)out[2] == 0x88 && (uint8_t)out[3] == 0xCE && (uint8_t)out[4] == 0x99 && (uint8_t)out[5] == 0x20 && (uint8_t)out[6] == 0xCE && (uint8_t)out[7] == 0xA3);
    n = fdk_utf8_case("\xC4\xB0\xCC\x87", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'İ̇' lower",
          n == 5 && (uint8_t)out[0] == 0x69 && (uint8_t)out[1] == 0xCC && (uint8_t)out[2] == 0x87 && (uint8_t)out[3] == 0xCC && (uint8_t)out[4] == 0x87);
    n = fdk_utf8_case("\xCF\x89\x63\xC4\xB0", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: 'ωcİ' title turkish",
          n == 6 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xA9 && (uint8_t)out[2] == 0x63 && (uint8_t)out[3] == 0x69 && (uint8_t)out[4] == 0xCC && (uint8_t)out[5] == 0x87);
    n = fdk_utf8_case("\xCD\xB0\xCE\xA3\x69\xCE\x86\x69", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: 'ͰΣiΆi' title turkish",
          n == 8 && (uint8_t)out[0] == 0xCD && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xCF && (uint8_t)out[3] == 0x83 && (uint8_t)out[4] == 0x69 && (uint8_t)out[5] == 0xCE && (uint8_t)out[6] == 0xAC && (uint8_t)out[7] == 0x69);
    n = fdk_utf8_case("\xC4\xB1\xC3\x9F", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ıß' upper",
          n == 3 && (uint8_t)out[0] == 0x49 && (uint8_t)out[1] == 0x53 && (uint8_t)out[2] == 0x53);
    n = fdk_utf8_case("\xE1\xBA\x96\xE1\xBE\x80", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ẖᾀ' upper",
          n == 8 && (uint8_t)out[0] == 0x48 && (uint8_t)out[1] == 0xCC && (uint8_t)out[2] == 0xB1 && (uint8_t)out[3] == 0xE1 && (uint8_t)out[4] == 0xBC && (uint8_t)out[5] == 0x88 && (uint8_t)out[6] == 0xCE && (uint8_t)out[7] == 0x99);
    n = fdk_utf8_case("\xCE\x86\xCE\x91\x63\x20\xC4\xAE", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ΆΑc Į' title",
          n == 8 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0x86 && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0xB1 && (uint8_t)out[4] == 0x63 && (uint8_t)out[5] == 0x20 && (uint8_t)out[6] == 0xC4 && (uint8_t)out[7] == 0xAE);
    n = fdk_utf8_case("\x20\xC4\xB0\xC7\xB1", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: ' İǱ' upper",
          n == 5 && (uint8_t)out[0] == 0x20 && (uint8_t)out[1] == 0xC4 && (uint8_t)out[2] == 0xB0 && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0xB1);
    n = fdk_utf8_case("\xC3\x80\xC4\xB0", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'Àİ' title",
          n == 5 && (uint8_t)out[0] == 0xC3 && (uint8_t)out[1] == 0x80 && (uint8_t)out[2] == 0x69 && (uint8_t)out[3] == 0xCC && (uint8_t)out[4] == 0x87);
    n = fdk_utf8_case("\x58\x49\xC7\x86\xC4\xB1\x63", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'XIǆıc' title",
          n == 7 && (uint8_t)out[0] == 0x58 && (uint8_t)out[1] == 0x69 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0x86 && (uint8_t)out[4] == 0xC4 && (uint8_t)out[5] == 0xB1 && (uint8_t)out[6] == 0x63);
    n = fdk_utf8_case("\xC7\xB3\xE1\xBA\x9B\x69\xEF\xBD\x81\xC4\xAE\x62\xE1\xBA\x9B", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ǳẛiａĮbẛ' lower",
          n == 15 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0xB3 && (uint8_t)out[2] == 0xE1 && (uint8_t)out[3] == 0xBA && (uint8_t)out[4] == 0x9B && (uint8_t)out[5] == 0x69 && (uint8_t)out[6] == 0xEF && (uint8_t)out[7] == 0xBD && (uint8_t)out[8] == 0x81 && (uint8_t)out[9] == 0xC4 && (uint8_t)out[10] == 0xAF && (uint8_t)out[11] == 0x62 && (uint8_t)out[12] == 0xE1 && (uint8_t)out[13] == 0xBA && (uint8_t)out[14] == 0x9B);
    n = fdk_utf8_case("\xC7\x84\xC4\xB0\xCE\x86\x69\xCD\x85\xCF\x82", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ǄİΆiͅς' lower",
          n == 12 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x86 && (uint8_t)out[2] == 0x69 && (uint8_t)out[3] == 0xCC && (uint8_t)out[4] == 0x87 && (uint8_t)out[5] == 0xCE && (uint8_t)out[6] == 0xAC && (uint8_t)out[7] == 0x69 && (uint8_t)out[8] == 0xCD && (uint8_t)out[9] == 0x85 && (uint8_t)out[10] == 0xCF && (uint8_t)out[11] == 0x82);
    n = fdk_utf8_case("\x69\xE1\xBC\x80\x20\xC7\x86\xC4\xB0\xE1\xBA\x96\xE1\xBA\x96", out, sizeof(out),
                     FDK_CASE_UPPER | FDK_CASE_TURKISH);
    check("case: 'iἀ ǆİẖẖ' upper turkish",
          n == 16 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xE1 && (uint8_t)out[3] == 0xBC && (uint8_t)out[4] == 0x88 && (uint8_t)out[5] == 0x20 && (uint8_t)out[6] == 0xC7 && (uint8_t)out[7] == 0x84 && (uint8_t)out[8] == 0xC4 && (uint8_t)out[9] == 0xB0 && (uint8_t)out[10] == 0x48 && (uint8_t)out[11] == 0xCC && (uint8_t)out[12] == 0xB1 && (uint8_t)out[13] == 0x48 && (uint8_t)out[14] == 0xCC && (uint8_t)out[15] == 0xB1);
    n = fdk_utf8_case("\xCF\x82\xCD\xB0", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ςͰ' lower",
          n == 4 && (uint8_t)out[0] == 0xCF && (uint8_t)out[1] == 0x82 && (uint8_t)out[2] == 0xCD && (uint8_t)out[3] == 0xB1);
    n = fdk_utf8_case("\xC7\xB2\x59", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ǲY' lower",
          n == 3 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0xB3 && (uint8_t)out[2] == 0x79);
    n = fdk_utf8_case("\xC7\x86\xCF\x82\xC4\xB1\xC4\xB1\xE1\xBA\x9E", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ǆςııẞ' title",
          n == 10 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x84 && (uint8_t)out[2] == 0xCF && (uint8_t)out[3] == 0x82 && (uint8_t)out[4] == 0xC4 && (uint8_t)out[5] == 0xB1 && (uint8_t)out[6] == 0xC4 && (uint8_t)out[7] == 0xB1 && (uint8_t)out[8] == 0xC3 && (uint8_t)out[9] == 0x9F);
    n = fdk_utf8_case("\x20\x49", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: ' I' upper",
          n == 2 && (uint8_t)out[0] == 0x20 && (uint8_t)out[1] == 0x49);
    n = fdk_utf8_case("\x61", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: 'a' title turkish",
          n == 1 && (uint8_t)out[0] == 0x41);
    n = fdk_utf8_case("\xC7\x84", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'Ǆ' upper",
          n == 2 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x84);
    n = fdk_utf8_case("\x49\xC7\xB3\xE1\xBA\x9B\x58\xC4\xB1", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'IǳẛXı' lower",
          n == 9 && (uint8_t)out[0] == 0x69 && (uint8_t)out[1] == 0xC7 && (uint8_t)out[2] == 0xB3 && (uint8_t)out[3] == 0xE1 && (uint8_t)out[4] == 0xBA && (uint8_t)out[5] == 0x9B && (uint8_t)out[6] == 0x78 && (uint8_t)out[7] == 0xC4 && (uint8_t)out[8] == 0xB1);
    n = fdk_utf8_case("\xCE\x86", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'Ά' title",
          n == 2 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0x86);
    n = fdk_utf8_case("\xC4\xB0\xE1\xBE\x80\x20", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'İᾀ ' title",
          n == 6 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xE1 && (uint8_t)out[3] == 0xBE && (uint8_t)out[4] == 0x80 && (uint8_t)out[5] == 0x20);
    n = fdk_utf8_case("\xC3\x80\xEF\xBD\x81\xC7\x86\xC7\xB1\xC7\xB1\xCF\x82", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ÀａǆǱǱς' lower",
          n == 13 && (uint8_t)out[0] == 0xC3 && (uint8_t)out[1] == 0xA0 && (uint8_t)out[2] == 0xEF && (uint8_t)out[3] == 0xBD && (uint8_t)out[4] == 0x81 && (uint8_t)out[5] == 0xC7 && (uint8_t)out[6] == 0x86 && (uint8_t)out[7] == 0xC7 && (uint8_t)out[8] == 0xB3 && (uint8_t)out[9] == 0xC7 && (uint8_t)out[10] == 0xB3 && (uint8_t)out[11] == 0xCF && (uint8_t)out[12] == 0x82);
    n = fdk_utf8_case("\xE1\xBE\x80\xC4\xB0", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: 'ᾀİ' title turkish",
          n == 8 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xBC && (uint8_t)out[2] == 0x88 && (uint8_t)out[3] == 0xCE && (uint8_t)out[4] == 0x99 && (uint8_t)out[5] == 0x69 && (uint8_t)out[6] == 0xCC && (uint8_t)out[7] == 0x87);
    n = fdk_utf8_case("\xE1\xBA\x9B", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'ẛ' lower turkish",
          n == 3 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x9B);
    n = fdk_utf8_case("\xE1\xBA\x9B\xC7\xB3\xC3\x9F\xC3\x9F\x49", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'ẛǳßßI' lower turkish",
          n == 11 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x9B && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0xB3 && (uint8_t)out[5] == 0xC3 && (uint8_t)out[6] == 0x9F && (uint8_t)out[7] == 0xC3 && (uint8_t)out[8] == 0x9F && (uint8_t)out[9] == 0xC4 && (uint8_t)out[10] == 0xB1);
    n = fdk_utf8_case("\xE1\xBA\x9E\xC7\x85\xC4\xB1\xE1\xBC\x80\xCF\x89", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ẞǅıἀω' title",
          n == 12 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x9E && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0x86 && (uint8_t)out[5] == 0xC4 && (uint8_t)out[6] == 0xB1 && (uint8_t)out[7] == 0xE1 && (uint8_t)out[8] == 0xBC && (uint8_t)out[9] == 0x80 && (uint8_t)out[10] == 0xCF && (uint8_t)out[11] == 0x89);
    n = fdk_utf8_case("\xC4\xB1\xC4\xAE\x5A\xCE\x8C\x59\xC4\xB0\xE1\xBC\x80", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ıĮZΌYİἀ' title",
          n == 13 && (uint8_t)out[0] == 0x49 && (uint8_t)out[1] == 0xC4 && (uint8_t)out[2] == 0xAF && (uint8_t)out[3] == 0x7A && (uint8_t)out[4] == 0xCF && (uint8_t)out[5] == 0x8C && (uint8_t)out[6] == 0x79 && (uint8_t)out[7] == 0x69 && (uint8_t)out[8] == 0xCC && (uint8_t)out[9] == 0x87 && (uint8_t)out[10] == 0xE1 && (uint8_t)out[11] == 0xBC && (uint8_t)out[12] == 0x80);
    n = fdk_utf8_case("\xCD\xB0\x58", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ͰX' title",
          n == 3 && (uint8_t)out[0] == 0xCD && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0x78);
    n = fdk_utf8_case("\xC4\xB0\xCF\x82", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'İς' upper",
          n == 4 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0xA3);
    n = fdk_utf8_case("\xCE\x91\xE1\xBA\x96\xCD\xB0", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ΑẖͰ' title",
          n == 7 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0x91 && (uint8_t)out[2] == 0xE1 && (uint8_t)out[3] == 0xBA && (uint8_t)out[4] == 0x96 && (uint8_t)out[5] == 0xCD && (uint8_t)out[6] == 0xB1);
    n = fdk_utf8_case("\xC4\xB0\xE1\xBE\x80\xE1\xBE\x80\xCF\x82", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'İᾀᾀς' upper",
          n == 14 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xE1 && (uint8_t)out[3] == 0xBC && (uint8_t)out[4] == 0x88 && (uint8_t)out[5] == 0xCE && (uint8_t)out[6] == 0x99 && (uint8_t)out[7] == 0xE1 && (uint8_t)out[8] == 0xBC && (uint8_t)out[9] == 0x88 && (uint8_t)out[10] == 0xCE && (uint8_t)out[11] == 0x99 && (uint8_t)out[12] == 0xCE && (uint8_t)out[13] == 0xA3);
    n = fdk_utf8_case("\xCE\x8C\xE1\xBC\x80\x62\xE1\xBA\x9B\x62\xCF\x82\xC7\x84", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ΌἀbẛbςǄ' upper",
          n == 14 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0x8C && (uint8_t)out[2] == 0xE1 && (uint8_t)out[3] == 0xBC && (uint8_t)out[4] == 0x88 && (uint8_t)out[5] == 0x42 && (uint8_t)out[6] == 0xE1 && (uint8_t)out[7] == 0xB9 && (uint8_t)out[8] == 0xA0 && (uint8_t)out[9] == 0x42 && (uint8_t)out[10] == 0xCE && (uint8_t)out[11] == 0xA3 && (uint8_t)out[12] == 0xC7 && (uint8_t)out[13] == 0x84);
    n = fdk_utf8_case("\x63\xC4\xB0\xCD\x85\x20\x20", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'cİͅ  ' upper",
          n == 7 && (uint8_t)out[0] == 0x43 && (uint8_t)out[1] == 0xC4 && (uint8_t)out[2] == 0xB0 && (uint8_t)out[3] == 0xCE && (uint8_t)out[4] == 0x99 && (uint8_t)out[5] == 0x20 && (uint8_t)out[6] == 0x20);
    n = fdk_utf8_case("\xE1\xBC\x80\xCF\x89\xC4\xB1", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ἀωı' lower",
          n == 7 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xBC && (uint8_t)out[2] == 0x80 && (uint8_t)out[3] == 0xCF && (uint8_t)out[4] == 0x89 && (uint8_t)out[5] == 0xC4 && (uint8_t)out[6] == 0xB1);
    n = fdk_utf8_case("\xCF\x89\x20\xC7\x85\xCE\x91\xCD\x85\xE1\xBC\x80", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ω ǅᾼἀ' upper",
          n == 12 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xA9 && (uint8_t)out[2] == 0x20 && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0x84 && (uint8_t)out[5] == 0xCE && (uint8_t)out[6] == 0x91 && (uint8_t)out[7] == 0xCE && (uint8_t)out[8] == 0x99 && (uint8_t)out[9] == 0xE1 && (uint8_t)out[10] == 0xBC && (uint8_t)out[11] == 0x88);
    n = fdk_utf8_case("\xC4\xB1", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ı' upper",
          n == 1 && (uint8_t)out[0] == 0x49);
    n = fdk_utf8_case("\xCE\x8C\x20\xC4\xB0\x49\xC7\xB3\xC4\xB0\xC3\xA9", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'Ό İIǳİé' title",
          n == 13 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0x8C && (uint8_t)out[2] == 0x20 && (uint8_t)out[3] == 0xC4 && (uint8_t)out[4] == 0xB0 && (uint8_t)out[5] == 0x69 && (uint8_t)out[6] == 0xC7 && (uint8_t)out[7] == 0xB3 && (uint8_t)out[8] == 0x69 && (uint8_t)out[9] == 0xCC && (uint8_t)out[10] == 0x87 && (uint8_t)out[11] == 0xC3 && (uint8_t)out[12] == 0xA9);
    n = fdk_utf8_case("\xC4\xB1\xC7\xB2\x58\xCE\x86\xEF\xBD\x81\xC7\x84", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ıǲXΆａǄ' upper",
          n == 11 && (uint8_t)out[0] == 0x49 && (uint8_t)out[1] == 0xC7 && (uint8_t)out[2] == 0xB1 && (uint8_t)out[3] == 0x58 && (uint8_t)out[4] == 0xCE && (uint8_t)out[5] == 0x86 && (uint8_t)out[6] == 0xEF && (uint8_t)out[7] == 0xBC && (uint8_t)out[8] == 0xA1 && (uint8_t)out[9] == 0xC7 && (uint8_t)out[10] == 0x84);
    n = fdk_utf8_case("\xC4\xB0\xE1\xBA\x96", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'İẖ' upper",
          n == 5 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0x48 && (uint8_t)out[3] == 0xCC && (uint8_t)out[4] == 0xB1);
    n = fdk_utf8_case("\xC4\xAE\xC7\x85\xC7\x84\xCF\x89\xEF\xBD\x81", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ĮǅǄωａ' upper",
          n == 11 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xAE && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0x84 && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0x84 && (uint8_t)out[6] == 0xCE && (uint8_t)out[7] == 0xA9 && (uint8_t)out[8] == 0xEF && (uint8_t)out[9] == 0xBC && (uint8_t)out[10] == 0xA1);
    n = fdk_utf8_case("\xC7\x85\xCE\x86\xC7\x85\x69\xE1\xBA\x96\xC7\x86\xC3\x9F", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ǅΆǅiẖǆß' upper",
          n == 14 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x84 && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0x86 && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0x84 && (uint8_t)out[6] == 0x49 && (uint8_t)out[7] == 0x48 && (uint8_t)out[8] == 0xCC && (uint8_t)out[9] == 0xB1 && (uint8_t)out[10] == 0xC7 && (uint8_t)out[11] == 0x84 && (uint8_t)out[12] == 0x53 && (uint8_t)out[13] == 0x53);
    n = fdk_utf8_case("\x5A\xCD\x85\xC7\xB1", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ZͅǱ' lower",
          n == 5 && (uint8_t)out[0] == 0x7A && (uint8_t)out[1] == 0xCD && (uint8_t)out[2] == 0x85 && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0xB3);
    n = fdk_utf8_case("\xCD\x85\xC7\x84\xC7\x84\x61\xE1\xBE\x80\x49", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'ͅǄǄaᾀI' lower turkish",
          n == 12 && (uint8_t)out[0] == 0xCD && (uint8_t)out[1] == 0x85 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0x86 && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0x86 && (uint8_t)out[6] == 0x61 && (uint8_t)out[7] == 0xE1 && (uint8_t)out[8] == 0xBE && (uint8_t)out[9] == 0x80 && (uint8_t)out[10] == 0xC4 && (uint8_t)out[11] == 0xB1);
    n = fdk_utf8_case("\xC4\xAE\x20\x20\xC7\xB1\xCE\x91\xCE\x8C\xC4\xB0", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'Į  ǱΑΌİ' upper",
          n == 12 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xAE && (uint8_t)out[2] == 0x20 && (uint8_t)out[3] == 0x20 && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0xB1 && (uint8_t)out[6] == 0xCE && (uint8_t)out[7] == 0x91 && (uint8_t)out[8] == 0xCE && (uint8_t)out[9] == 0x8C && (uint8_t)out[10] == 0xC4 && (uint8_t)out[11] == 0xB0);
    n = fdk_utf8_case("\xEF\xBD\x81", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'ａ' lower turkish",
          n == 3 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xBD && (uint8_t)out[2] == 0x81);
    n = fdk_utf8_case("\xC4\xB0", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'İ' title",
          n == 2 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0);
    n = fdk_utf8_case("\xCD\x85\xCF\x82\xCE\x8C", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ͅςΌ' lower",
          n == 6 && (uint8_t)out[0] == 0xCD && (uint8_t)out[1] == 0x85 && (uint8_t)out[2] == 0xCF && (uint8_t)out[3] == 0x82 && (uint8_t)out[4] == 0xCF && (uint8_t)out[5] == 0x8C);
    n = fdk_utf8_case("\xC7\xB3\xC7\xB1\xC3\x80", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ǳǱÀ' upper",
          n == 6 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0xB1 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0xB1 && (uint8_t)out[4] == 0xC3 && (uint8_t)out[5] == 0x80);
    n = fdk_utf8_case("\xE1\xBA\x96", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ẖ' upper",
          n == 3 && (uint8_t)out[0] == 0x48 && (uint8_t)out[1] == 0xCC && (uint8_t)out[2] == 0xB1);
    n = fdk_utf8_case("\xCF\x82\x63\xC7\x85\xCF\x89\xC4\xB1", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ςcǅωı' upper",
          n == 8 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xA3 && (uint8_t)out[2] == 0x43 && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0x84 && (uint8_t)out[5] == 0xCE && (uint8_t)out[6] == 0xA9 && (uint8_t)out[7] == 0x49);
    n = fdk_utf8_case("\xCE\x86\xCF\x89\xE1\xBA\x9B\xCD\x85\xCD\xB0\xC4\xAE", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ΆωẛͅͰĮ' title",
          n == 13 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0x86 && (uint8_t)out[2] == 0xCF && (uint8_t)out[3] == 0x89 && (uint8_t)out[4] == 0xE1 && (uint8_t)out[5] == 0xBA && (uint8_t)out[6] == 0x9B && (uint8_t)out[7] == 0xCD && (uint8_t)out[8] == 0x85 && (uint8_t)out[9] == 0xCD && (uint8_t)out[10] == 0xB1 && (uint8_t)out[11] == 0xC4 && (uint8_t)out[12] == 0xAF);
    n = fdk_utf8_case("\xC3\x9F\x61", out, sizeof(out),
                     FDK_CASE_UPPER | FDK_CASE_TURKISH);
    check("case: 'ßa' upper turkish",
          n == 3 && (uint8_t)out[0] == 0x53 && (uint8_t)out[1] == 0x53 && (uint8_t)out[2] == 0x41);
    n = fdk_utf8_case("\xC4\xB1\x20\x61", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ı a' title",
          n == 3 && (uint8_t)out[0] == 0x49 && (uint8_t)out[1] == 0x20 && (uint8_t)out[2] == 0x41);
    n = fdk_utf8_case("\xC4\xB0\xCF\x82", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'İς' upper",
          n == 4 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0xA3);
    n = fdk_utf8_case("\x63\xC4\xB0\xEF\xBD\x81\xCF\x82\xE1\xBC\x80", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'cİａςἀ' lower",
          n == 12 && (uint8_t)out[0] == 0x63 && (uint8_t)out[1] == 0x69 && (uint8_t)out[2] == 0xCC && (uint8_t)out[3] == 0x87 && (uint8_t)out[4] == 0xEF && (uint8_t)out[5] == 0xBD && (uint8_t)out[6] == 0x81 && (uint8_t)out[7] == 0xCF && (uint8_t)out[8] == 0x82 && (uint8_t)out[9] == 0xE1 && (uint8_t)out[10] == 0xBC && (uint8_t)out[11] == 0x80);
    n = fdk_utf8_case("\xC4\xAE", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'Į' lower",
          n == 2 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xAF);
    n = fdk_utf8_case("\xCE\x86\xCE\x91\xC7\xB2\xCD\xB0\x69", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ΆΑǲͰi' lower",
          n == 9 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xAC && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0xB1 && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0xB3 && (uint8_t)out[6] == 0xCD && (uint8_t)out[7] == 0xB1 && (uint8_t)out[8] == 0x69);
    n = fdk_utf8_case("\x20\xC4\xB0\xE1\xBA\x9B\xC4\xB1\x20\xC7\x85", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: ' İẛı ǅ' lower turkish",
          n == 12 && (uint8_t)out[0] == 0x20 && (uint8_t)out[1] == 0x69 && (uint8_t)out[2] == 0xCC && (uint8_t)out[3] == 0x87 && (uint8_t)out[4] == 0xE1 && (uint8_t)out[5] == 0xBA && (uint8_t)out[6] == 0x9B && (uint8_t)out[7] == 0xC4 && (uint8_t)out[8] == 0xB1 && (uint8_t)out[9] == 0x20 && (uint8_t)out[10] == 0xC7 && (uint8_t)out[11] == 0x86);
    n = fdk_utf8_case("\xCF\x82\xE1\xBA\x96\xCF\x82\x63", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ςẖςc' upper",
          n == 8 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xA3 && (uint8_t)out[2] == 0x48 && (uint8_t)out[3] == 0xCC && (uint8_t)out[4] == 0xB1 && (uint8_t)out[5] == 0xCE && (uint8_t)out[6] == 0xA3 && (uint8_t)out[7] == 0x43);
    n = fdk_utf8_case("\xC7\x86\xC7\x85\xC7\xB1", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ǆǅǱ' lower",
          n == 6 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x86 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0x86 && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0xB3);
    n = fdk_utf8_case("\x69\xCD\xB0\xC4\xAE\xC4\xB1", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'iͰĮı' lower",
          n == 7 && (uint8_t)out[0] == 0x69 && (uint8_t)out[1] == 0xCD && (uint8_t)out[2] == 0xB1 && (uint8_t)out[3] == 0xC4 && (uint8_t)out[4] == 0xAF && (uint8_t)out[5] == 0xC4 && (uint8_t)out[6] == 0xB1);
    n = fdk_utf8_case("\xE1\xBA\x96\xC7\x85\xC7\x84\xC7\xB3", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'ẖǅǄǳ' lower turkish",
          n == 9 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x96 && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0x86 && (uint8_t)out[5] == 0xC7 && (uint8_t)out[6] == 0x86 && (uint8_t)out[7] == 0xC7 && (uint8_t)out[8] == 0xB3);
    n = fdk_utf8_case("\xC3\x80\xC7\xB3", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'Àǳ' upper",
          n == 4 && (uint8_t)out[0] == 0xC3 && (uint8_t)out[1] == 0x80 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0xB1);
    n = fdk_utf8_case("\xC4\xB0\xC4\xB0\xC7\x84\xC7\x85\xC3\x80\xCF\x82\xE1\xBA\x96", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'İİǄǅÀςẖ' title",
          n == 16 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0x69 && (uint8_t)out[3] == 0xCC && (uint8_t)out[4] == 0x87 && (uint8_t)out[5] == 0xC7 && (uint8_t)out[6] == 0x86 && (uint8_t)out[7] == 0xC7 && (uint8_t)out[8] == 0x86 && (uint8_t)out[9] == 0xC3 && (uint8_t)out[10] == 0xA0 && (uint8_t)out[11] == 0xCF && (uint8_t)out[12] == 0x82 && (uint8_t)out[13] == 0xE1 && (uint8_t)out[14] == 0xBA && (uint8_t)out[15] == 0x96);
    n = fdk_utf8_case("\xE1\xBA\x96\xC4\xB1\xCE\x86\xCE\xA3\x20\xCD\x85\x69", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: 'ẖıΆΣ ͅi' title turkish",
          n == 14 && (uint8_t)out[0] == 0x48 && (uint8_t)out[1] == 0xCC && (uint8_t)out[2] == 0xB1 && (uint8_t)out[3] == 0xC4 && (uint8_t)out[4] == 0xB1 && (uint8_t)out[5] == 0xCE && (uint8_t)out[6] == 0xAC && (uint8_t)out[7] == 0xCF && (uint8_t)out[8] == 0x83 && (uint8_t)out[9] == 0x20 && (uint8_t)out[10] == 0xCD && (uint8_t)out[11] == 0x85 && (uint8_t)out[12] == 0xC4 && (uint8_t)out[13] == 0xB0);
    n = fdk_utf8_case("\xC4\xB0\xC7\xB2\xC7\xB2\xC4\xAE", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'İǲǲĮ' upper",
          n == 8 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0xB1 && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0xB1 && (uint8_t)out[6] == 0xC4 && (uint8_t)out[7] == 0xAE);
    n = fdk_utf8_case("\x69\xCE\x8C\x20\x20\xE1\xBC\x80", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'iΌ  ἀ' lower",
          n == 8 && (uint8_t)out[0] == 0x69 && (uint8_t)out[1] == 0xCF && (uint8_t)out[2] == 0x8C && (uint8_t)out[3] == 0x20 && (uint8_t)out[4] == 0x20 && (uint8_t)out[5] == 0xE1 && (uint8_t)out[6] == 0xBC && (uint8_t)out[7] == 0x80);
    n = fdk_utf8_case("\x49\xCF\x82\x5A\xC7\x85", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'IςZǅ' lower turkish",
          n == 7 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB1 && (uint8_t)out[2] == 0xCF && (uint8_t)out[3] == 0x82 && (uint8_t)out[4] == 0x7A && (uint8_t)out[5] == 0xC7 && (uint8_t)out[6] == 0x86);
    n = fdk_utf8_case("\xCD\xB0\xC4\xB1\xC4\xAE", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: 'ͰıĮ' title turkish",
          n == 6 && (uint8_t)out[0] == 0xCD && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xC4 && (uint8_t)out[3] == 0xB1 && (uint8_t)out[4] == 0xC4 && (uint8_t)out[5] == 0xAF);
    n = fdk_utf8_case("\xC7\x84\xC4\xB0\xC7\x86", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'Ǆİǆ' title",
          n == 7 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x84 && (uint8_t)out[2] == 0x69 && (uint8_t)out[3] == 0xCC && (uint8_t)out[4] == 0x87 && (uint8_t)out[5] == 0xC7 && (uint8_t)out[6] == 0x86);
    n = fdk_utf8_case("\xCE\x86\xC7\xB1\xC4\xB1\xC4\xB1\xC7\x84\xCD\xB0", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ΆǱııǄͰ' lower",
          n == 12 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xAC && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0xB3 && (uint8_t)out[4] == 0xC4 && (uint8_t)out[5] == 0xB1 && (uint8_t)out[6] == 0xC4 && (uint8_t)out[7] == 0xB1 && (uint8_t)out[8] == 0xC7 && (uint8_t)out[9] == 0x86 && (uint8_t)out[10] == 0xCD && (uint8_t)out[11] == 0xB1);
    n = fdk_utf8_case("\x20\x69\xC4\xB1\xC4\xB1\xCE\x86\xCE\x8C\xE1\xBE\x80", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: ' iııΆΌᾀ' title turkish",
          n == 14 && (uint8_t)out[0] == 0x20 && (uint8_t)out[1] == 0xC4 && (uint8_t)out[2] == 0xB0 && (uint8_t)out[3] == 0xC4 && (uint8_t)out[4] == 0xB1 && (uint8_t)out[5] == 0xC4 && (uint8_t)out[6] == 0xB1 && (uint8_t)out[7] == 0xCE && (uint8_t)out[8] == 0xAC && (uint8_t)out[9] == 0xCF && (uint8_t)out[10] == 0x8C && (uint8_t)out[11] == 0xE1 && (uint8_t)out[12] == 0xBE && (uint8_t)out[13] == 0x80);
    n = fdk_utf8_case("\x69\x61\xCF\x82\xC3\x80\xCD\x85\xC4\xAE\x58", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'iaςÀͅĮX' upper",
          n == 11 && (uint8_t)out[0] == 0x49 && (uint8_t)out[1] == 0x41 && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0xA3 && (uint8_t)out[4] == 0xC3 && (uint8_t)out[5] == 0x80 && (uint8_t)out[6] == 0xCE && (uint8_t)out[7] == 0x99 && (uint8_t)out[8] == 0xC4 && (uint8_t)out[9] == 0xAE && (uint8_t)out[10] == 0x58);
    n = fdk_utf8_case("\xCF\x89\xC7\xB1\x61\xE1\xBA\x9B\xC7\xB3", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ωǱaẛǳ' title",
          n == 10 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xA9 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0xB3 && (uint8_t)out[4] == 0x61 && (uint8_t)out[5] == 0xE1 && (uint8_t)out[6] == 0xBA && (uint8_t)out[7] == 0x9B && (uint8_t)out[8] == 0xC7 && (uint8_t)out[9] == 0xB3);
    n = fdk_utf8_case("\x20\xE1\xBE\x80", out, sizeof(out),
                     FDK_CASE_UPPER | FDK_CASE_TURKISH);
    check("case: ' ᾀ' upper turkish",
          n == 6 && (uint8_t)out[0] == 0x20 && (uint8_t)out[1] == 0xE1 && (uint8_t)out[2] == 0xBC && (uint8_t)out[3] == 0x88 && (uint8_t)out[4] == 0xCE && (uint8_t)out[5] == 0x99);
    n = fdk_utf8_case("\xC7\x84\x20\xC4\xAE\x69", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'Ǆ Įi' lower turkish",
          n == 6 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x86 && (uint8_t)out[2] == 0x20 && (uint8_t)out[3] == 0xC4 && (uint8_t)out[4] == 0xAF && (uint8_t)out[5] == 0x69);
    n = fdk_utf8_case("\xC7\xB1\x69\xE1\xBA\x96\xE1\xBA\x96", out, sizeof(out),
                     FDK_CASE_UPPER | FDK_CASE_TURKISH);
    check("case: 'Ǳiẖẖ' upper turkish",
          n == 10 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0xB1 && (uint8_t)out[2] == 0xC4 && (uint8_t)out[3] == 0xB0 && (uint8_t)out[4] == 0x48 && (uint8_t)out[5] == 0xCC && (uint8_t)out[6] == 0xB1 && (uint8_t)out[7] == 0x48 && (uint8_t)out[8] == 0xCC && (uint8_t)out[9] == 0xB1);
    n = fdk_utf8_case("\x20\x49\xC7\xB1", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: ' IǱ' upper",
          n == 4 && (uint8_t)out[0] == 0x20 && (uint8_t)out[1] == 0x49 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0xB1);
    n = fdk_utf8_case("\xC7\x85\x20\xCF\x82", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ǅ ς' lower",
          n == 5 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x86 && (uint8_t)out[2] == 0x20 && (uint8_t)out[3] == 0xCF && (uint8_t)out[4] == 0x82);
    n = fdk_utf8_case("\x59\x69\xCD\xB0\xCF\x89\x62\xCF\x89", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'YiͰωbω' lower",
          n == 9 && (uint8_t)out[0] == 0x79 && (uint8_t)out[1] == 0x69 && (uint8_t)out[2] == 0xCD && (uint8_t)out[3] == 0xB1 && (uint8_t)out[4] == 0xCF && (uint8_t)out[5] == 0x89 && (uint8_t)out[6] == 0x62 && (uint8_t)out[7] == 0xCF && (uint8_t)out[8] == 0x89);
    n = fdk_utf8_case("\x63\xCE\x91\xCE\x8C", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'cΑΌ' title",
          n == 5 && (uint8_t)out[0] == 0x43 && (uint8_t)out[1] == 0xCE && (uint8_t)out[2] == 0xB1 && (uint8_t)out[3] == 0xCF && (uint8_t)out[4] == 0x8C);
    n = fdk_utf8_case("\x69\xE1\xBA\x96\xC7\xB3\x49\x61\xEF\xBD\x81", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'iẖǳIaａ' upper",
          n == 11 && (uint8_t)out[0] == 0x49 && (uint8_t)out[1] == 0x48 && (uint8_t)out[2] == 0xCC && (uint8_t)out[3] == 0xB1 && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0xB1 && (uint8_t)out[6] == 0x49 && (uint8_t)out[7] == 0x41 && (uint8_t)out[8] == 0xEF && (uint8_t)out[9] == 0xBC && (uint8_t)out[10] == 0xA1);
    n = fdk_utf8_case("\xCF\x89", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ω' lower",
          n == 2 && (uint8_t)out[0] == 0xCF && (uint8_t)out[1] == 0x89);
    n = fdk_utf8_case("\x69\xE1\xBA\x9E\xCE\x91", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'iẞΑ' title",
          n == 5 && (uint8_t)out[0] == 0x49 && (uint8_t)out[1] == 0xC3 && (uint8_t)out[2] == 0x9F && (uint8_t)out[3] == 0xCE && (uint8_t)out[4] == 0xB1);
    n = fdk_utf8_case("\xC7\xB3\x69", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ǳi' title",
          n == 3 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0xB1 && (uint8_t)out[2] == 0x69);
    n = fdk_utf8_case("\x69\x69\x69\xEF\xBD\x81\xCE\x86\xC7\xB3\xC7\xB3", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: 'iiiａΆǳǳ' title turkish",
          n == 13 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0x69 && (uint8_t)out[3] == 0x69 && (uint8_t)out[4] == 0xEF && (uint8_t)out[5] == 0xBD && (uint8_t)out[6] == 0x81 && (uint8_t)out[7] == 0xCE && (uint8_t)out[8] == 0xAC && (uint8_t)out[9] == 0xC7 && (uint8_t)out[10] == 0xB3 && (uint8_t)out[11] == 0xC7 && (uint8_t)out[12] == 0xB3);
    n = fdk_utf8_case("\xC7\xB2\xC7\x84\x61\xCE\x86\xC4\xAE\xC4\xB0", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ǲǄaΆĮİ' lower",
          n == 12 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0xB3 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0x86 && (uint8_t)out[4] == 0x61 && (uint8_t)out[5] == 0xCE && (uint8_t)out[6] == 0xAC && (uint8_t)out[7] == 0xC4 && (uint8_t)out[8] == 0xAF && (uint8_t)out[9] == 0x69 && (uint8_t)out[10] == 0xCC && (uint8_t)out[11] == 0x87);
    n = fdk_utf8_case("\x49\x49\xC3\x80\xCF\x82", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'IIÀς' lower",
          n == 6 && (uint8_t)out[0] == 0x69 && (uint8_t)out[1] == 0x69 && (uint8_t)out[2] == 0xC3 && (uint8_t)out[3] == 0xA0 && (uint8_t)out[4] == 0xCF && (uint8_t)out[5] == 0x82);
    n = fdk_utf8_case("\xC7\x85\xCF\x89\xCF\x82\x69", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: 'ǅωςi' title turkish",
          n == 7 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x84 && (uint8_t)out[2] == 0xCF && (uint8_t)out[3] == 0x89 && (uint8_t)out[4] == 0xCF && (uint8_t)out[5] == 0x82 && (uint8_t)out[6] == 0x69);
    n = fdk_utf8_case("\xC7\x86\x69\xEF\xBD\x81\x20\xCE\xA3", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ǆiａ Σ' lower",
          n == 9 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x86 && (uint8_t)out[2] == 0x69 && (uint8_t)out[3] == 0xEF && (uint8_t)out[4] == 0xBD && (uint8_t)out[5] == 0x81 && (uint8_t)out[6] == 0x20 && (uint8_t)out[7] == 0xCF && (uint8_t)out[8] == 0x83);
    n = fdk_utf8_case("\xCF\x82\xCF\x89\x20\xE1\xBE\x80", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ςω ᾀ' title",
          n == 10 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xA3 && (uint8_t)out[2] == 0xCF && (uint8_t)out[3] == 0x89 && (uint8_t)out[4] == 0x20 && (uint8_t)out[5] == 0xE1 && (uint8_t)out[6] == 0xBC && (uint8_t)out[7] == 0x88 && (uint8_t)out[8] == 0xCE && (uint8_t)out[9] == 0x99);
    n = fdk_utf8_case("\xC7\xB2\xC7\xB2\xC7\xB2\xC7\xB1\x49\xCF\x82\xCE\x8C", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ǲǲǲǱIςΌ' lower",
          n == 13 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0xB3 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0xB3 && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0xB3 && (uint8_t)out[6] == 0xC7 && (uint8_t)out[7] == 0xB3 && (uint8_t)out[8] == 0x69 && (uint8_t)out[9] == 0xCF && (uint8_t)out[10] == 0x82 && (uint8_t)out[11] == 0xCF && (uint8_t)out[12] == 0x8C);
    n = fdk_utf8_case("\xCE\x91\xC4\xB1\xC7\xB1\xCE\x86\x69", out, sizeof(out),
                     FDK_CASE_UPPER | FDK_CASE_TURKISH);
    check("case: 'ΑıǱΆi' upper turkish",
          n == 9 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0x91 && (uint8_t)out[2] == 0x49 && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0xB1 && (uint8_t)out[5] == 0xCE && (uint8_t)out[6] == 0x86 && (uint8_t)out[7] == 0xC4 && (uint8_t)out[8] == 0xB0);
    n = fdk_utf8_case("\xE1\xBC\x80\xC7\x84\xC7\xB1\x62\xCF\x82\xC4\xB0\xE1\xBC\x80", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ἀǄǱbςİἀ' title",
          n == 16 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xBC && (uint8_t)out[2] == 0x88 && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0x86 && (uint8_t)out[5] == 0xC7 && (uint8_t)out[6] == 0xB3 && (uint8_t)out[7] == 0x62 && (uint8_t)out[8] == 0xCF && (uint8_t)out[9] == 0x82 && (uint8_t)out[10] == 0x69 && (uint8_t)out[11] == 0xCC && (uint8_t)out[12] == 0x87 && (uint8_t)out[13] == 0xE1 && (uint8_t)out[14] == 0xBC && (uint8_t)out[15] == 0x80);
    n = fdk_utf8_case("\x58\xC7\xB1\xC4\xB0\xC7\x86\x20\xC7\x84\xCD\xB0", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'XǱİǆ ǄͰ' lower",
          n == 13 && (uint8_t)out[0] == 0x78 && (uint8_t)out[1] == 0xC7 && (uint8_t)out[2] == 0xB3 && (uint8_t)out[3] == 0x69 && (uint8_t)out[4] == 0xCC && (uint8_t)out[5] == 0x87 && (uint8_t)out[6] == 0xC7 && (uint8_t)out[7] == 0x86 && (uint8_t)out[8] == 0x20 && (uint8_t)out[9] == 0xC7 && (uint8_t)out[10] == 0x86 && (uint8_t)out[11] == 0xCD && (uint8_t)out[12] == 0xB1);
    n = fdk_utf8_case("\xCD\x85\x20\xE1\xBA\x9E", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ͅ ẞ' title",
          n == 6 && (uint8_t)out[0] == 0xCD && (uint8_t)out[1] == 0x85 && (uint8_t)out[2] == 0x20 && (uint8_t)out[3] == 0xE1 && (uint8_t)out[4] == 0xBA && (uint8_t)out[5] == 0x9E);
    n = fdk_utf8_case("\xC4\xB1\xE1\xBE\x80\x5A\xC4\xAE", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ıᾀZĮ' lower",
          n == 8 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB1 && (uint8_t)out[2] == 0xE1 && (uint8_t)out[3] == 0xBE && (uint8_t)out[4] == 0x80 && (uint8_t)out[5] == 0x7A && (uint8_t)out[6] == 0xC4 && (uint8_t)out[7] == 0xAF);
    n = fdk_utf8_case("\xE1\xBA\x96\xC3\x80\xE1\xBA\x96", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'ẖÀẖ' lower turkish",
          n == 8 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x96 && (uint8_t)out[3] == 0xC3 && (uint8_t)out[4] == 0xA0 && (uint8_t)out[5] == 0xE1 && (uint8_t)out[6] == 0xBA && (uint8_t)out[7] == 0x96);
    n = fdk_utf8_case("\xC7\xB1\xC4\xAE\x49\xCE\xA3\xCF\x89\x63\x20", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'ǱĮIΣωc ' lower",
          n == 11 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0xB3 && (uint8_t)out[2] == 0xC4 && (uint8_t)out[3] == 0xAF && (uint8_t)out[4] == 0x69 && (uint8_t)out[5] == 0xCF && (uint8_t)out[6] == 0x83 && (uint8_t)out[7] == 0xCF && (uint8_t)out[8] == 0x89 && (uint8_t)out[9] == 0x63 && (uint8_t)out[10] == 0x20);
    n = fdk_utf8_case("\xCD\xB0\x59", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ͰY' title",
          n == 3 && (uint8_t)out[0] == 0xCD && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0x79);
    n = fdk_utf8_case("\xC4\xB0\xCE\x8C\xC7\xB2\xE1\xBE\x80", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'İΌǲᾀ' upper",
          n == 11 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0x8C && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0xB1 && (uint8_t)out[6] == 0xE1 && (uint8_t)out[7] == 0xBC && (uint8_t)out[8] == 0x88 && (uint8_t)out[9] == 0xCE && (uint8_t)out[10] == 0x99);
    n = fdk_utf8_case("\xC4\xB1", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ı' upper",
          n == 1 && (uint8_t)out[0] == 0x49);
    n = fdk_utf8_case("\xE1\xBA\x9E\xC7\x84\x69\xCF\x82\x20\xE1\xBC\x80\xCF\x82", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ẞǄiς ἀς' upper",
          n == 14 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xBA && (uint8_t)out[2] == 0x9E && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0x84 && (uint8_t)out[5] == 0x49 && (uint8_t)out[6] == 0xCE && (uint8_t)out[7] == 0xA3 && (uint8_t)out[8] == 0x20 && (uint8_t)out[9] == 0xE1 && (uint8_t)out[10] == 0xBC && (uint8_t)out[11] == 0x88 && (uint8_t)out[12] == 0xCE && (uint8_t)out[13] == 0xA3);
    n = fdk_utf8_case("\xCF\x89\xC7\x85\xCF\x82\xCD\xB0\xC3\xA9", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ωǅςͰé' upper",
          n == 10 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xA9 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0x84 && (uint8_t)out[4] == 0xCE && (uint8_t)out[5] == 0xA3 && (uint8_t)out[6] == 0xCD && (uint8_t)out[7] == 0xB0 && (uint8_t)out[8] == 0xC3 && (uint8_t)out[9] == 0x89);
    n = fdk_utf8_case("\xE1\xBA\x96\xC7\xB1\xC4\xB1\xE1\xBA\x9B", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ẖǱıẛ' title",
          n == 10 && (uint8_t)out[0] == 0x48 && (uint8_t)out[1] == 0xCC && (uint8_t)out[2] == 0xB1 && (uint8_t)out[3] == 0xC7 && (uint8_t)out[4] == 0xB3 && (uint8_t)out[5] == 0xC4 && (uint8_t)out[6] == 0xB1 && (uint8_t)out[7] == 0xE1 && (uint8_t)out[8] == 0xBA && (uint8_t)out[9] == 0x9B);
    n = fdk_utf8_case("\xE1\xBA\x9E", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'ẞ' lower turkish",
          n == 2 && (uint8_t)out[0] == 0xC3 && (uint8_t)out[1] == 0x9F);
    n = fdk_utf8_case("\xC4\xB0\xE1\xBC\x80\x69\x59\xE1\xBA\x96\xC7\x85\x20", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'İἀiYẖǅ ' title",
          n == 13 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xE1 && (uint8_t)out[3] == 0xBC && (uint8_t)out[4] == 0x80 && (uint8_t)out[5] == 0x69 && (uint8_t)out[6] == 0x79 && (uint8_t)out[7] == 0xE1 && (uint8_t)out[8] == 0xBA && (uint8_t)out[9] == 0x96 && (uint8_t)out[10] == 0xC7 && (uint8_t)out[11] == 0x86 && (uint8_t)out[12] == 0x20);
    n = fdk_utf8_case("\xCE\x86", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'Ά' title",
          n == 2 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0x86);
    n = fdk_utf8_case("\x62\xC4\xAE\xCD\xB0\x58\xCE\x8C\xC4\xB0", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'bĮͰXΌİ' upper",
          n == 10 && (uint8_t)out[0] == 0x42 && (uint8_t)out[1] == 0xC4 && (uint8_t)out[2] == 0xAE && (uint8_t)out[3] == 0xCD && (uint8_t)out[4] == 0xB0 && (uint8_t)out[5] == 0x58 && (uint8_t)out[6] == 0xCE && (uint8_t)out[7] == 0x8C && (uint8_t)out[8] == 0xC4 && (uint8_t)out[9] == 0xB0);
    n = fdk_utf8_case("\xCE\x86\xC7\xB2\xCE\x91\xE1\xBA\x9B\xCD\x85\x49", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ΆǲΑẛͅI' title",
          n == 12 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0x86 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0xB3 && (uint8_t)out[4] == 0xCE && (uint8_t)out[5] == 0xB1 && (uint8_t)out[6] == 0xE1 && (uint8_t)out[7] == 0xBA && (uint8_t)out[8] == 0x9B && (uint8_t)out[9] == 0xCD && (uint8_t)out[10] == 0x85 && (uint8_t)out[11] == 0x69);
    n = fdk_utf8_case("\xCE\x91\xC7\x84\xCE\x8C\x49\xC7\xB3", out, sizeof(out),
                     FDK_CASE_LOWER | FDK_CASE_TURKISH);
    check("case: 'ΑǄΌIǳ' lower turkish",
          n == 10 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xB1 && (uint8_t)out[2] == 0xC7 && (uint8_t)out[3] == 0x86 && (uint8_t)out[4] == 0xCF && (uint8_t)out[5] == 0x8C && (uint8_t)out[6] == 0xC4 && (uint8_t)out[7] == 0xB1 && (uint8_t)out[8] == 0xC7 && (uint8_t)out[9] == 0xB3);
    n = fdk_utf8_case("\xC7\x85\xC4\xB0\x20\xEF\xBD\x81\xC4\xAE\xC7\xB2\xC4\xB0", out, sizeof(out),
                     FDK_CASE_TITLE | FDK_CASE_TURKISH);
    check("case: 'ǅİ ａĮǲİ' title turkish",
          n == 16 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x84 && (uint8_t)out[2] == 0x69 && (uint8_t)out[3] == 0xCC && (uint8_t)out[4] == 0x87 && (uint8_t)out[5] == 0x20 && (uint8_t)out[6] == 0xEF && (uint8_t)out[7] == 0xBC && (uint8_t)out[8] == 0xA1 && (uint8_t)out[9] == 0xC4 && (uint8_t)out[10] == 0xAF && (uint8_t)out[11] == 0xC7 && (uint8_t)out[12] == 0xB3 && (uint8_t)out[13] == 0x69 && (uint8_t)out[14] == 0xCC && (uint8_t)out[15] == 0x87);
    n = fdk_utf8_case("\xCF\x82\xCE\x8C\xC3\x80", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ςΌÀ' title",
          n == 6 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xA3 && (uint8_t)out[2] == 0xCF && (uint8_t)out[3] == 0x8C && (uint8_t)out[4] == 0xC3 && (uint8_t)out[5] == 0xA0);
    n = fdk_utf8_case("\xC7\x84\xC3\x9F\xCD\x85\xC4\xB1\xC7\x84\xE1\xBC\x80", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'ǄßͅıǄἀ' upper",
          n == 12 && (uint8_t)out[0] == 0xC7 && (uint8_t)out[1] == 0x84 && (uint8_t)out[2] == 0x53 && (uint8_t)out[3] == 0x53 && (uint8_t)out[4] == 0xCE && (uint8_t)out[5] == 0x99 && (uint8_t)out[6] == 0x49 && (uint8_t)out[7] == 0xC7 && (uint8_t)out[8] == 0x84 && (uint8_t)out[9] == 0xE1 && (uint8_t)out[10] == 0xBC && (uint8_t)out[11] == 0x88);
    n = fdk_utf8_case("\x62", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'b' upper",
          n == 1 && (uint8_t)out[0] == 0x42);
    n = fdk_utf8_case("\xC4\xB0\xCF\x89\xC7\x86", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'İωǆ' upper",
          n == 6 && (uint8_t)out[0] == 0xC4 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xCE && (uint8_t)out[3] == 0xA9 && (uint8_t)out[4] == 0xC7 && (uint8_t)out[5] == 0x84);
    n = fdk_utf8_case("\x49\xCD\xB0\xCE\x8C\x69\x59\xE1\xBA\x96\xC7\x84", out, sizeof(out),
                     FDK_CASE_UPPER);
    check("case: 'IͰΌiYẖǄ' upper",
          n == 12 && (uint8_t)out[0] == 0x49 && (uint8_t)out[1] == 0xCD && (uint8_t)out[2] == 0xB0 && (uint8_t)out[3] == 0xCE && (uint8_t)out[4] == 0x8C && (uint8_t)out[5] == 0x49 && (uint8_t)out[6] == 0x59 && (uint8_t)out[7] == 0x48 && (uint8_t)out[8] == 0xCC && (uint8_t)out[9] == 0xB1 && (uint8_t)out[10] == 0xC7 && (uint8_t)out[11] == 0x84);
    n = fdk_utf8_case("\xE1\xBA\x9B\x49\xCD\xB0\x62\xC4\xB1", out, sizeof(out),
                     FDK_CASE_UPPER | FDK_CASE_TURKISH);
    check("case: 'ẛIͰbı' upper turkish",
          n == 8 && (uint8_t)out[0] == 0xE1 && (uint8_t)out[1] == 0xB9 && (uint8_t)out[2] == 0xA0 && (uint8_t)out[3] == 0x49 && (uint8_t)out[4] == 0xCD && (uint8_t)out[5] == 0xB0 && (uint8_t)out[6] == 0x42 && (uint8_t)out[7] == 0x49);
    n = fdk_utf8_case("\x61", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'a' title",
          n == 1 && (uint8_t)out[0] == 0x41);
    n = fdk_utf8_case("\xCF\x89\xE1\xBE\x80", out, sizeof(out),
                     FDK_CASE_TITLE);
    check("case: 'ωᾀ' title",
          n == 5 && (uint8_t)out[0] == 0xCE && (uint8_t)out[1] == 0xA9 && (uint8_t)out[2] == 0xE1 && (uint8_t)out[3] == 0xBE && (uint8_t)out[4] == 0x80);
    n = fdk_utf8_case("\xC4\xB0\xE1\xBE\x80\xC7\x85\xC7\x84\xC4\xAE\xC4\xB1", out, sizeof(out),
                     FDK_CASE_LOWER);
    check("case: 'İᾀǅǄĮı' lower",
          n == 14 && (uint8_t)out[0] == 0x69 && (uint8_t)out[1] == 0xCC && (uint8_t)out[2] == 0x87 && (uint8_t)out[3] == 0xE1 && (uint8_t)out[4] == 0xBE && (uint8_t)out[5] == 0x80 && (uint8_t)out[6] == 0xC7 && (uint8_t)out[7] == 0x86 && (uint8_t)out[8] == 0xC7 && (uint8_t)out[9] == 0x86 && (uint8_t)out[10] == 0xC4 && (uint8_t)out[11] == 0xAF && (uint8_t)out[12] == 0xC4 && (uint8_t)out[13] == 0xB1);

    /* Indic basics: pre-base matras move before their consonant
     * cluster (spacing matras end the cluster) */
    n = fdk_shape_indic("\xE0\xA4\x95\xE0\xA4\xBF", out, sizeof(out));
    check("indic: ki",
          n == 6 && (uint8_t)out[0] == 0xE0 && (uint8_t)out[1] == 0xA4 && (uint8_t)out[2] == 0xBF && (uint8_t)out[3] == 0xE0 && (uint8_t)out[4] == 0xA4 && (uint8_t)out[5] == 0x95);
    n = fdk_shape_indic("\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xB7\xE0\xA4\xBF", out, sizeof(out));
    check("indic: kSa+i conjunct cluster",
          n == 12 && (uint8_t)out[0] == 0xE0 && (uint8_t)out[1] == 0xA4 && (uint8_t)out[2] == 0xBF && (uint8_t)out[3] == 0xE0 && (uint8_t)out[4] == 0xA4 && (uint8_t)out[5] == 0x95 && (uint8_t)out[6] == 0xE0 && (uint8_t)out[7] == 0xA5 && (uint8_t)out[8] == 0x8D && (uint8_t)out[9] == 0xE0 && (uint8_t)out[10] == 0xA4 && (uint8_t)out[11] == 0xB7);
    n = fdk_shape_indic("\xE0\xA4\x95\xE0\xA4\xBE\xE0\xA4\xBF", out, sizeof(out));
    check("indic: kA+i spacing matra breaks cluster",
          n == 9 && (uint8_t)out[0] == 0xE0 && (uint8_t)out[1] == 0xA4 && (uint8_t)out[2] == 0x95 && (uint8_t)out[3] == 0xE0 && (uint8_t)out[4] == 0xA4 && (uint8_t)out[5] == 0xBE && (uint8_t)out[6] == 0xE0 && (uint8_t)out[7] == 0xA4 && (uint8_t)out[8] == 0xBF);
    n = fdk_shape_indic("\xE0\xA6\x95\xE0\xA6\xBF", out, sizeof(out));
    check("indic: bengali ki",
          n == 6 && (uint8_t)out[0] == 0xE0 && (uint8_t)out[1] == 0xA6 && (uint8_t)out[2] == 0xBF && (uint8_t)out[3] == 0xE0 && (uint8_t)out[4] == 0xA6 && (uint8_t)out[5] == 0x95);
    n = fdk_shape_indic("\xE0\xAE\x95\xE0\xAE\xBF", out, sizeof(out));
    check("indic: tamil ki",
          n == 6 && (uint8_t)out[0] == 0xE0 && (uint8_t)out[1] == 0xAE && (uint8_t)out[2] == 0xBF && (uint8_t)out[3] == 0xE0 && (uint8_t)out[4] == 0xAE && (uint8_t)out[5] == 0x95);
    n = fdk_shape_indic("\xE0\xB0\x95\xE0\xB0\xBF", out, sizeof(out));
    check("indic: telugu ki",
          n == 6 && (uint8_t)out[0] == 0xE0 && (uint8_t)out[1] == 0xB0 && (uint8_t)out[2] == 0xBF && (uint8_t)out[3] == 0xE0 && (uint8_t)out[4] == 0xB0 && (uint8_t)out[5] == 0x95);
    n = fdk_shape_indic("\x61\x62", out, sizeof(out));
    check("indic: latin passes through",
          n == 2 && (uint8_t)out[0] == 0x61 && (uint8_t)out[1] == 0x62);
    n = fdk_shape_indic("\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xB0\xE0\xA4\xBF", out, sizeof(out));
    check("indic: kri-ish with virama-ra",
          n == 12 && (uint8_t)out[0] == 0xE0 && (uint8_t)out[1] == 0xA4 && (uint8_t)out[2] == 0xBF && (uint8_t)out[3] == 0xE0 && (uint8_t)out[4] == 0xA4 && (uint8_t)out[5] == 0x95 && (uint8_t)out[6] == 0xE0 && (uint8_t)out[7] == 0xA5 && (uint8_t)out[8] == 0x8D && (uint8_t)out[9] == 0xE0 && (uint8_t)out[10] == 0xA4 && (uint8_t)out[11] == 0xB0);
    n = fdk_shape_indic("\xE0\xA4\x95\xE0\xA4\xBF\xE0\xA4\xAE\xE0\xA4\xBF", out, sizeof(out));
    check("indic: kimi two matras",
          n == 12 && (uint8_t)out[0] == 0xE0 && (uint8_t)out[1] == 0xA4 && (uint8_t)out[2] == 0xBF && (uint8_t)out[3] == 0xE0 && (uint8_t)out[4] == 0xA4 && (uint8_t)out[5] == 0x95 && (uint8_t)out[6] == 0xE0 && (uint8_t)out[7] == 0xA4 && (uint8_t)out[8] == 0xBF && (uint8_t)out[9] == 0xE0 && (uint8_t)out[10] == 0xA4 && (uint8_t)out[11] == 0xAE);

    if (fails) {
        printf("ucd_test: %d FAILURES\n", fails);
        return 1;
    }
    printf("ucd_test: all Unicode checks passed\n");
    return 0;
}

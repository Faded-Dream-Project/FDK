/*
 * hyphen_regression — hyphenation patterns in TeX's format on generated
 * pattern sets: Liang's algorithm (the dots of a word's ends, a pattern
 * counts when it matches whole, odd digits only, the maximum of two
 * patterns at one gap), the minima, the exceptions, case, letters
 * outside ASCII, words with a digit or an apostrophe, the file format
 * (comments, malformed tokens, several blocks, the minima of the file,
 * the dictionary format of hunspell and libhyphen) and the errors; the
 * paragraph cuts a word that does not fit at its last point that does
 * and draws the hyphen. The English patterns are compared with pyphen
 * by the self test (tests/clients/hyphen_probe.c).
 */
#include <fdk/fdk.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("hyphen_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

/* the points of a word must be these byte offsets (-1 ends the list) */
static bool points_are(const fdk_hyphenator *h, const char *text, ...)
{
    int got[64], n = fdk_hyphenator_points(h, text, (int)strlen(text), got, 64);
    va_list ap;
    int want[64], m = 0;
    va_start(ap, text);
    for (int v = va_arg(ap, int); v >= 0 && m < 64; v = va_arg(ap, int))
        want[m++] = v;
    va_end(ap);
    if (n != m) {
        printf("hyphen_regression: %s: %d points, %d expected\n", text, n, m);
        return false;
    }
    for (int i = 0; i < m; i++)
        if (got[i] != want[i]) {
            printf("hyphen_regression: %s: point %d is %d, %d expected\n", text, i, got[i], want[i]);
            return false;
        }
    return true;
}

/* the main set: English-looking patterns, letters outside ASCII */
static const char *const SET_A =
    "% a generated pattern set for the regression\n"
    "\\patterns{\n"
    ".hy3 hy3ph he2ph phen5a .ph4 y2p % a comment inside the block\n"
    "ab1cd ab2cd abc3de e2n\n"
    "üb3er .σ2υν συν3 из3ме\n"
    ".b4c b5c. bad..tok .a.b4 a1.2b a45b 1234 . 1a\n"
    "}\n"
    "\\hyphenation{\n"
    "as-so-ciate Hy-phen-A-tion qu-uu-x bad- -bad b--ad\n"
    "}\n";

/* a second block, and the minima of the file */
static const char *const SET_B =
    "\\patterns{ab1cd}\n"
    "\\lefthyphenmin=3 \\righthyphenmin=4\n"
    "\\patterns{zz8zz}\n";

static void test_loader(void)
{
    int np = -1, ne = -1, left = -1, right = -1;
    fdk_hyphenator *h = fdk_hyphenator_load_mem(SET_A, strlen(SET_A));
    CHECK(h, "the set loads: %s", fdk_last_error());
    if (!h)
        return;
    /* 17 patterns: the six malformed tokens are left out; three
     * exceptions: the three broken ones are left out */
    CHECK(fdk_hyphenator_stats(h, &np, &ne) && np == 17 && ne == 3,
          "17 patterns and 3 exceptions (got %d and %d)", np, ne);
    fdk_hyphenator_minima(h, &left, &right);
    CHECK(left == 2 && right == 3, "the minima default to 2 and 3 (got %d and %d)", left, right);

    /* Liang's algorithm: the dots of a word's end, odd digits only */
    CHECK(points_are(h, "hyphen", 2, -1), "hyphen -> hy-phen");
    CHECK(points_are(h, "Hyphenations", 2, 6, -1), "case does not matter");
    CHECK(points_are(h, "HYPHENATIONS", 2, 6, -1), "nor capitals");
    /* .ph4 is even, and phen5a needs an a after the phen */
    CHECK(points_are(h, "phenomenon", -1), "phenomenon has no point");
    /* the maximum of two patterns at one gap: ab1cd and ab2cd give 2 */
    CHECK(points_are(h, "abcdef", 3, -1), "abcdef: the even value wins at the first gap");
    /* .b4c and b5c. never meet a word of three letters with room */
    CHECK(points_are(h, "bcb", -1), "bcb is too short");
    /* several words, the spaces between them */
    CHECK(points_are(h, "the hyphen", 6, -1), "the hyphen: the second word's point");
    CHECK(points_are(h, "hyphen hyphenations", 2, 9, 13, -1), "two words");
    /* the minima: fewer letters after the hyphen than the right minimum
     * (hyphenations: a, t, i, o, n, s follow its second point) */
    CHECK(fdk_hyphenator_set_minima(h, 2, 6), "the minima are set");
    CHECK(points_are(h, "hyphenations", 2, 6, -1), "six letters after the hyphen are enough");
    CHECK(fdk_hyphenator_set_minima(h, 2, 7), "the minima are set");
    CHECK(points_are(h, "hyphenations", 2, -1), "seven are not");
    CHECK(fdk_hyphenator_set_minima(h, 2, 4), "the minima are set");
    CHECK(points_are(h, "hyphen", 2, -1), "hyphen with a right minimum of 4: four letters after");
    CHECK(fdk_hyphenator_set_minima(h, 2, 5), "the minima are set");
    CHECK(points_are(h, "hyphen", -1), "five letters after are too many for hyphen");
    CHECK(fdk_hyphenator_set_minima(h, 3, 3), "the minima are set");
    CHECK(points_are(h, "hyphenations", 6, -1), "a left minimum of 3 drops the first point");
    CHECK(fdk_hyphenator_set_minima(h, 1, 1), "the minima are set");
    /* a leading digit without a dot marks the gap before the letter it
     * precedes, wherever that letter stands in the word */
    CHECK(points_are(h, "ba", 1, -1), "1a with minima of 1: b-a");
    CHECK(points_are(h, "ab", -1), "the gap before the first letter is never a point");
    CHECK(points_are(h, "hyphen", 2, -1), "hyphen with minima of 1");
    CHECK(!fdk_hyphenator_set_minima(h, 0, 3) && !fdk_hyphenator_set_minima(h, 2, 0),
          "a minimum below 1 is refused");
    fdk_hyphenator_set_minima(h, 2, 3);
    /* letters outside ASCII: the offsets are bytes */
    CHECK(points_are(h, "überall", 3, 5, -1), "überall -> üb-er-all (1a before the a)");
    CHECK(points_are(h, "Überall", 3, 5, -1), "with a capital Umlaut");
    CHECK(points_are(h, "συνεκτική", 6, -1), "Greek letters");
    CHECK(points_are(h, "изменение", 4, -1), "Cyrillic letters");
    /* a combining mark stays with its letter: caf\xC3\xA9 as e + U+0301
     * has the same points as the composed form */
    CHECK(points_are(h, "cafés", -1) && points_are(h, "cafe\xCC\x81" "s", -1),
          "a decomposed letter is one letter");
    /* words with a digit are left alone */
    CHECK(points_are(h, "hy2phen", -1), "a digit inside a word");
    CHECK(points_are(h, "hyphen2", -1), "a digit after a word");
    CHECK(points_are(h, "2hyphen", -1), "a digit before a word");
    /* an apostrophe continues the word and blocks its gap */
    CHECK(points_are(h, "hy'phen", -1), "an apostrophe at the point");
    CHECK(points_are(h, "hy\xE2\x80\x99" "phenation", 9, -1), "a typographic apostrophe");
    /* the exceptions win over the patterns, without the minima */
    CHECK(points_are(h, "associate", 2, 4, -1), "as-so-ciate");
    CHECK(points_are(h, "Associate", 2, 4, -1), "As-so-ciate");
    CHECK(points_are(h, "hyphenation", 2, 6, 7, -1), "Hy-phen-A-tion overrides the patterns");
    CHECK(points_are(h, "quuux", 2, 4, -1), "qu-uu-x: a point after one letter");
    CHECK(points_are(h, "quux", -1), "quux is not the exception's word");
    /* nothing to hyphenate */
    CHECK(points_are(h, "", -1), "no text");
    CHECK(points_are(h, "123 456, !", -1), "no letters");
    CHECK(points_are(h, "hy", -1), "two letters");
    /* the count is returned even when the array is small */
    int two[2];
    CHECK(fdk_hyphenator_points(h, "hyphenation", 11, two, 2) == 3 && two[0] == 2 && two[1] == 6,
          "the count is returned for a small array");
    CHECK(fdk_hyphenator_points(h, "hyphenation", 11, NULL, 0) == 3, "cap 0 counts the points");
    /* bad input */
    CHECK(fdk_hyphenator_points(h, "hy\xFFphen", 7, two, 2) == -1, "invalid UTF-8 fails");
    CHECK(fdk_hyphenator_points(NULL, "hy", 2, two, 2) == -1, "no hyphenator");
    CHECK(fdk_hyphenator_points(h, "hy", -1, two, 2) == -1, "a negative length");
    CHECK(fdk_hyphenator_points(h, "hy", 2, NULL, 2) == -1, "no array");
    CHECK(!fdk_hyphenator_stats(NULL, &np, &ne) && !fdk_hyphenator_set_minima(NULL, 2, 3),
          "the other functions refuse NULL");
    fdk_hyphenator_minima(NULL, &left, &right);
    CHECK(left == 2 && right == 3, "the defaults of no hyphenator");
    fdk_hyphenator_destroy(h);

    /* several blocks, the minima of the file */
    h = fdk_hyphenator_load_mem(SET_B, strlen(SET_B));
    CHECK(h, "the second set loads: %s", fdk_last_error());
    if (h) {
        CHECK(fdk_hyphenator_stats(h, &np, &ne) && np == 2 && ne == 0,
              "two patterns in two blocks (got %d)", np);
        fdk_hyphenator_minima(h, &left, &right);
        CHECK(left == 3 && right == 4, "the file's minima are 3 and 4 (got %d and %d)", left, right);
        /* with ab1cd alone the first gap of abcdef is odd, but the left
         * minimum of 3 holds it (two letters before); the gap of
         * zabcdefg has three before and five after */
        CHECK(points_are(h, "abcdef", -1), "abcdef with ab1cd and minima 3 and 4");
        CHECK(points_are(h, "zabcdefg", 3, -1), "zabcdefg: room on both sides");
        CHECK(points_are(h, "zzzzzzzzz", -1), "zz8zz: an even value");
        fdk_hyphenator_destroy(h);
    }
    /* what does not load */
    CHECK(!fdk_hyphenator_load_mem("% only a comment\n", strlen("% only a comment\n")), "a file without patterns");
    CHECK(!fdk_hyphenator_load_mem("", 0), "an empty file");
    CHECK(!fdk_hyphenator_load_mem("\\patterns{abc", 13), "an unterminated block");
    CHECK(!fdk_hyphenator_load(NULL), "no path");
    CHECK(!fdk_hyphenator_load("/nonexistent/hyph-xx.tex"), "a missing file");
    CHECK(strlen(fdk_last_error()) > 0, "the last error is set");
    /* a file of the disk */
    const char *path = "/tmp/fdk_hyphen_regression.tex";
    FILE *fp = fopen(path, "wb");
    CHECK(fp != NULL, "the pattern file is written");
    if (fp) {
        fwrite(SET_A, 1, strlen(SET_A), fp);
        fclose(fp);
        fdk_hyphenator *f = fdk_hyphenator_load(path);
        CHECK(f && points_are(f, "hyphenations", 2, 6, -1), "a pattern file loads from disk");
        fdk_hyphenator_destroy(f);
        remove(path);
    }
    fdk_hyphenator_destroy(NULL);
}

/* ---- the paragraph ----------------------------------------------------- */

#ifndef FDK_PARA_FONT
#define FDK_PARA_FONT "build/examples/fixture.ttf"
#endif

/* the rightmost ink of a canvas's first rows */
static int ink_right(fdk_canvas *cv, int rows)
{
    const fdk_color *px = fdk_canvas_pixels(cv);
    int w = fdk_canvas_width(cv), h = fdk_canvas_height(cv), right = -1;
    if (rows < h)
        h = rows;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (fdk_color_r(px[y * w + x]) < 128 && x > right)
                right = x;
    return right;
}

static void test_paragraph(void)
{
    fdk_font *font = fdk_font_load_px(FDK_PARA_FONT, 0, 20);
    CHECK(font, "the font loads: %s", fdk_last_error());
    if (!font)
        return;
    static const char *const SET_P = "\\patterns{.hy3 hy3ph he2ph phen5a .ph4 y2p}\n";
    fdk_hyphenator *h = fdk_hyphenator_load_mem(SET_P, strlen(SET_P));
    CHECK(h, "the set loads");
    if (!h) {
        fdk_font_destroy(font);
        return;
    }
    /* a wrap width of ten letters: hyphenation (eleven letters) does not
     * fit a line and is cut at its points hy-phen-ation; without the
     * hyphenator the words are cut after ten letters, in six lines */
    const char *text = "hyphenation hyphenation hyphenation";
    int width = fdk_text_width_266(font, "hyphenati", -1);
    fdk_paragraph *p = fdk_paragraph_create(text, -1);
    fdk_paragraph_set_font(p, font);
    fdk_paragraph_set_width(p, width);
    CHECK(fdk_paragraph_line_count(p) == 6, "six lines without hyphenation");
    fdk_paragraph_set_hyphenator(p, h);
    CHECK(fdk_paragraph_hyphenator(p) == h, "the hyphenator is kept");
    int lines = fdk_paragraph_line_count(p);
    CHECK(lines == 5, "five lines: hyphen-, ation hy-, phen, ation hy-, phenation (got %d)", lines);
    int hyphenated = 0;
    for (int i = 0; i < lines; i++) {
        fdk_line_info info;
        CHECK(fdk_paragraph_line(p, i, &info), "line %d", i);
        if (i + 1 < lines) {
            /* a line that is not the last ends after a space, or at a
             * point of its word (after hy or after hyphen) and the next
             * line starts with the rest of that word */
            size_t n = (size_t)(info.end - info.start);
            bool at_point = (n >= 2 && memcmp(text + info.end - 2, "hy", 2) == 0) ||
                            (n >= 6 && memcmp(text + info.end - 6, "hyphen", 6) == 0);
            bool at_space = text[info.end] == ' ';
            bool next_ok = at_space || memcmp(text + info.end, "phen", 4) == 0 ||
                           memcmp(text + info.end, "ation", 5) == 0;
            CHECK(at_point || at_space, "line %d ends at a hyphen point or a space (%d..%d)", i,
                  info.start, info.end);
            CHECK(next_ok, "line %d is followed by the rest of its word", i + 1);
            hyphenated += at_point && !at_space;
        } else {
            CHECK(info.end == (int)strlen(text), "the last line ends the text");
        }
    }
    CHECK(hyphenated == 3, "three lines are hyphenated (got %d)", hyphenated);
    /* a hyphen is drawn after every line but the last: the first line's
     * ink reaches past its letters */
    fdk_canvas *cv = fdk_canvas_create(width / 64 + 64, 200);
    CHECK(cv, "the canvas");
    if (cv) {
        fdk_canvas_clear(cv, 0xFFFFFFFF);
        fdk_canvas_draw_paragraph(cv, p, 0, 0);
        fdk_line_info first;
        fdk_paragraph_line(p, 0, &first);
        int letters = fdk_text_width_266(font, text + first.start, first.end - first.start) / 64;
        int hyphen = fdk_text_width_266(font, "-", 1) / 64;
        int ink = ink_right(cv, FDK_26_6_ROUND(first.height));
        CHECK(ink > letters && ink <= letters + hyphen,
              "a hyphen is inked after the first line's letters (ink to %d, the letters end "
              "at %d, the hyphen is %d px)",
              ink, letters, hyphen);
        fdk_canvas_destroy(cv);
    }
    /* a word that fits is never hyphenated */
    fdk_paragraph *q = fdk_paragraph_create("hyphenation", -1);
    fdk_paragraph_set_font(q, font);
    fdk_paragraph_set_width(q, fdk_text_width_266(font, "hyphenation", -1) + 64);
    fdk_paragraph_set_hyphenator(q, h);
    CHECK(fdk_paragraph_line_count(q) == 1, "a word that fits stays on one line");
    fdk_paragraph_destroy(q);
    fdk_paragraph_destroy(p);
    fdk_hyphenator_destroy(h);
    fdk_font_destroy(font);
}

/* ---- the dictionary format --------------------------------------------- */

/* the hunspell and libhyphen dictionary format: an encoding name on the
 * first line, the minima, one pattern per line */
static const char *const DIC =
    "UTF-8\n"
    "LEFTHYPHENMIN 2\n"
    "RIGHTHYPHENMIN 3\n"
    "% a comment\n"
    ".hy3\n"
    "hy3ph phen5a .ph4\n"
    "bad..tok\n";

static void test_dic(void)
{
    int np = -1, ne = -1, left = -1, right = -1;
    fdk_hyphenator *h = fdk_hyphenator_load_mem(DIC, strlen(DIC));
    CHECK(h, "the dictionary loads: %s", fdk_last_error());
    if (!h) {
        fdk_hyphenator_destroy(h);
        return;
    }
    CHECK(fdk_hyphenator_stats(h, &np, &ne) && np == 4 && ne == 0, "four patterns (got %d)", np);
    fdk_hyphenator_minima(h, &left, &right);
    CHECK(left == 2 && right == 3, "the dictionary's minima (got %d and %d)", left, right);
    CHECK(points_are(h, "hyphenation", 2, 6, -1), "the dictionary's points");
    fdk_hyphenator_destroy(h);
    h = fdk_hyphenator_load_mem("UTF-8\nLEFTHYPHENMIN 3\nRIGHTHYPHENMIN 4\n.abc1de\n", strlen("UTF-8\nLEFTHYPHENMIN 3\nRIGHTHYPHENMIN 4\n.abc1de\n"));
    CHECK(h, "a dictionary with other minima loads: %s", fdk_last_error());
    if (h) {
        fdk_hyphenator_minima(h, &left, &right);
        CHECK(left == 3 && right == 4, "the minima are read (got %d and %d)", left, right);
        CHECK(points_are(h, "abcdefg", 3, -1), "the point has three letters before and four after");
        CHECK(points_are(h, "abcdef", -1), "three letters after are too few");
        fdk_hyphenator_destroy(h);
    }
    CHECK(!fdk_hyphenator_load_mem("ISO8859-1\n.hy3\n", strlen("ISO8859-1\n.hy3\n")), "another encoding is refused");
    CHECK(strstr(fdk_last_error(), "ISO8859-1"), "the error names it: %s", fdk_last_error());
}

int main(void)
{
    test_loader();
    test_dic();
    test_paragraph();
    printf(fails ? "hyphen_regression: %d failure(s)\n"
                 : "hyphen_regression: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}

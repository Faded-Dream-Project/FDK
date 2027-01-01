/*
 * paragraph_regression — rich paragraphs: lines broken by the Unicode
 * rules at a wrap width, aligned or justified, ordered by the bidi
 * algorithm with carets on both sides of every glyph, hit tests,
 * selection boxes, caret movement, tab stops, elision, vertical
 * writing, per-run attributes and the font metrics decorations are
 * placed by. Layouts are checked against fdk_text_width_266 of the same
 * text (one line of one font measures the same both ways); ink is
 * checked on a canvas. A CJK font found through the system enumeration
 * exercises vertical writing; without one those checks are skipped
 * (said so), never counted as a pass. The generated test font (a line
 * gap of a fifth of its em) checks that a line is the font's own line
 * height tall on every machine, whatever its fonts say.
 */
#include <fdk/fdk.h>

#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, skips;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("paragraph_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

#define SKIP(...)                                                       \
    do {                                                                \
        skips++;                                                        \
        printf("paragraph_regression: SKIP %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__);                                            \
        printf("\n");                                                   \
    } while (0)

#define SANS "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
/* the generated test font (tests/gen_test_font.py: a line gap of 20
 * units at 100 units per em); the Makefile passes the built path */
#ifndef FDK_FIXTURE_FONT
#define FDK_FIXTURE_FONT "build/examples/fixture.ttf"
#endif
#ifndef FDK_VVAR_FIXTURE
#define FDK_VVAR_FIXTURE "build/vvar.ttf"
#endif
#define SANS_BOLD "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
#define RED 0xFFFF0000u
#define GREEN 0xFF00FF00u
#define BLUE 0xFF0000FFu
#define BLACK 0xFF000000u
#define WHITE 0xFFFFFFFFu
#define ARABIC_WORD "\xD8\xB1\xD8\xAC\xD9\x84" /* رجل */

static fdk_font *sans, *bold;

static int caret_x(const fdk_paragraph *p, int byte, fdk_caret_affinity a)
{
    fdk_rect_266 r;
    if (!fdk_paragraph_caret_rect(p, byte, a, &r))
        return -1;
    return r.x;
}

/* Text is blended through a gamma table, so a drawn colour is checked
 * by its dominant channels rather than exactly. */
typedef enum { INK_RED, INK_GREEN, INK_BLUE, INK_BLACK, INK_YELLOW, INK_WHITE } ink;

static bool is(fdk_color c, ink k)
{
    int r = fdk_color_r(c), g = fdk_color_g(c), b = fdk_color_b(c);
    switch (k) {
    case INK_RED:
        return r - (g > b ? g : b) > 150;
    case INK_GREEN:
        return g - (r > b ? r : b) > 120;
    case INK_BLUE:
        return b - (r > g ? r : g) > 150;
    case INK_BLACK:
        return r < 110 && g < 110 && b < 110 && r > g - 30 && r > b - 30 &&
               g > r - 30 && g > b - 30 && b > r - 30 && b > g - 30;
    case INK_YELLOW:
        return r > 200 && g > 200 && b < 110;
    case INK_WHITE:
        return r > 245 && g > 245 && b > 245;
    }
    return false;
}

/* the pixels of a colour in a box of the canvas (clipped to it) */
static int colour_in(fdk_canvas *cv, int x, int y, int w, int h, ink k)
{
    const fdk_color *px = fdk_canvas_pixels(cv);
    int cw = fdk_canvas_width(cv), ch = fdk_canvas_height(cv);
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > cw ? cw : x + w, y1 = y + h > ch ? ch : y + h;
    int n = 0;
    for (int j = y0; j < y1; j++)
        for (int i = x0; i < x1; i++)
            n += is(px[j * cw + i], k);
    return n;
}

/* the first and last rows and columns holding ink (anything but the
 * background) in a box; false when there is none */
static bool ink_bounds(fdk_canvas *cv, int x, int y, int w, int h, int *top, int *bottom,
                       int *left, int *right)
{
    const fdk_color *px = fdk_canvas_pixels(cv);
    int cw = fdk_canvas_width(cv), ch = fdk_canvas_height(cv);
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > cw ? cw : x + w, y1 = y + h > ch ? ch : y + h;
    bool any = false;
    *top = *left = 1 << 30;
    *bottom = *right = -1;
    for (int j = y0; j < y1; j++)
        for (int i = x0; i < x1; i++)
            if (!is(px[j * cw + i], INK_WHITE)) {
                any = true;
                if (j < *top)
                    *top = j;
                if (j > *bottom)
                    *bottom = j;
                if (i < *left)
                    *left = i;
                if (i > *right)
                    *right = i;
            }
    return any;
}

/* is a row (nearly) a solid line of a colour: the fraction of its
 * pixels of that colour */
static double row_coverage(fdk_canvas *cv, int y, int x, int w, ink k)
{
    int cw = fdk_canvas_width(cv), ch = fdk_canvas_height(cv);
    if (y < 0 || y >= ch || w <= 0)
        return 0;
    int x0 = x < 0 ? 0 : x, x1 = x + w > cw ? cw : x + w;
    return x1 > x0 ? (double)colour_in(cv, x0, y, x1 - x0, 1, k) / (x1 - x0) : 0;
}

/* ---- bad arguments ----------------------------------------------------- */

static void test_bad_arguments(void)
{
    CHECK(fdk_paragraph_create(NULL, 5) == NULL, "create(NULL, 5) must fail");
    fdk_paragraph *p = fdk_paragraph_create(NULL, 0);
    CHECK(p != NULL, "an empty paragraph can be made");
    fdk_paragraph_destroy(p);
    p = fdk_paragraph_create("abc", -1);
    CHECK(p && fdk_paragraph_line_count(p) == 1, "len < 0 measures the string");
    CHECK(fdk_paragraph_hit_test(NULL, 0, 0, NULL) == -1, "hit test of NULL");
    CHECK(fdk_paragraph_hit_test(p, 0, 0, NULL) == 0, "hit test before the text");
    fdk_line_info li;
    CHECK(!fdk_paragraph_line(NULL, 0, &li), "line of NULL");
    CHECK(!fdk_paragraph_line(p, 1, &li), "line past the end");
    CHECK(!fdk_paragraph_line(p, 0, NULL), "line without output");
    CHECK(fdk_paragraph_add_style(NULL, NULL) == -1, "style of NULL");
    fdk_run_style st = { 0, 2, NULL, BLACK, 0, false, false, 0 };
    CHECK(fdk_paragraph_add_style(p, NULL) == -1, "NULL style");
    st.start = 2;
    st.end = 1;
    CHECK(fdk_paragraph_add_style(p, &st) == -1, "an empty range is bad");
    st.start = -1;
    st.end = 2;
    CHECK(fdk_paragraph_add_style(p, &st) == -1, "a negative start is bad");
    st.start = 1;
    st.end = -1;
    CHECK(fdk_paragraph_add_style(p, &st) == 0, "a style to the end is added");
    CHECK(fdk_paragraph_add_style(p, &st) == 1, "a second style is added");
    fdk_paragraph_clear_styles(p);
    CHECK(fdk_paragraph_add_tab_stop(NULL, 64, FDK_TAB_LEFT) == -1, "tab stop of NULL");
    CHECK(fdk_paragraph_add_tab_stop(p, -64, FDK_TAB_LEFT) == -1, "a negative stop");
    CHECK(fdk_paragraph_add_tab_stop(p, 640, FDK_TAB_LEFT) == 0, "a stop is added");
    CHECK(fdk_paragraph_add_tab_stop(p, 640, FDK_TAB_RIGHT) == -1, "twice at one place");
    CHECK(fdk_paragraph_add_tab_stop(p, 1280, FDK_TAB_CENTER) == 1, "a second stop");
    fdk_paragraph_clear_tabs(p);
    fdk_rect_266 r;
    CHECK(!fdk_paragraph_caret_rect(NULL, 0, 0, &r), "caret rect of NULL");
    CHECK(!fdk_paragraph_caret_rect(p, 0, 0, NULL), "caret rect without output");
    CHECK(!fdk_paragraph_caret_rect(p, -1, 0, &r), "caret rect before the text");
    CHECK(!fdk_paragraph_caret_rect(p, 4, 0, &r), "caret rect past the text");
    CHECK(fdk_paragraph_caret_rect(p, 3, 0, &r) && r.x >= 0 && r.h > 0, "caret rect at the end");
    CHECK(fdk_paragraph_selection_rects(NULL, 0, 1, &r, 1) == -1, "selection of NULL");
    CHECK(fdk_paragraph_move_caret(NULL, 0, 0, FDK_MOVE_RIGHT, NULL) == -1, "move in NULL");
    CHECK(fdk_paragraph_move_caret(p, 4, 0, FDK_MOVE_RIGHT, NULL) == -1, "move past the text");
    CHECK(fdk_paragraph_caret_line(NULL, 0) == -1, "caret line of NULL");
    CHECK(fdk_paragraph_caret_line(p, 4) == -1, "caret line past the text");
    fdk_paragraph_set_ellipsis(p, NULL);
    CHECK(fdk_paragraph_ellipsized(p) == false, "a paragraph without a limit is not ellipsized");
    fdk_paragraph_destroy(p);
    fdk_paragraph_destroy(NULL);
    /* a paragraph without a font lays its lines out and answers */
    p = fdk_paragraph_create("some text", -1);
    fdk_paragraph_set_width(p, 50 * 64);
    CHECK(fdk_paragraph_line_count(p) == 1, "no font: one line, got %d",
          fdk_paragraph_line_count(p));
    CHECK(fdk_paragraph_height_266(p) > 0, "no font: a line height");
    CHECK(fdk_paragraph_move_caret(p, 0, 0, FDK_MOVE_RIGHT, NULL) == 1, "no font: movement");
    fdk_canvas *cv = fdk_canvas_create(40, 40);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 0, 0);
    fdk_canvas_draw_paragraph(cv, NULL, 0, 0);
    CHECK(colour_in(cv, 0, 0, 40, 40, INK_WHITE) == 1600, "no font: nothing is drawn");
    fdk_canvas_destroy(cv);
    fdk_paragraph_destroy(p);
}

/* ---- lines, widths, heights -------------------------------------------- */

static void test_lines(void)
{
    static const char pangram[] = "The quick brown fox jumps over the lazy dog";
    fdk_paragraph *p = fdk_paragraph_create(pangram, -1);
    fdk_paragraph_set_font(p, sans);
    CHECK(fdk_paragraph_font(p) == sans, "the paragraph keeps its font");
    /* unwrapped: one line as wide as the text */
    fdk_line_info li;
    CHECK(fdk_paragraph_line_count(p) == 1, "no width: one line");
    CHECK(fdk_paragraph_line(p, 0, &li) && li.start == 0 && li.end == (int)strlen(pangram),
          "one line holds the text");
    int w = fdk_text_width_266(sans, pangram, -1);
    CHECK(li.width == w, "the line is as wide as the text: %d vs %d", li.width, w);
    CHECK(fdk_paragraph_width_266(p) == w, "the paragraph's width");
    int lh = fdk_font_line_height_266(sans);
    CHECK(li.height == lh && fdk_paragraph_height_266(p) == lh, "the font's line height");
    CHECK(li.baseline == fdk_font_ascent_266(sans) + (lh - fdk_font_ascent_266(sans) -
                                                      fdk_font_descent_266(sans)) / 2,
          "the baseline sits under half the leading");
    CHECK(li.ascent == li.baseline, "the first line's ascent is its baseline");
    CHECK(caret_x(p, 0, FDK_AFFINITY_AFTER) == 0 && caret_x(p, (int)strlen(pangram),
                                                             FDK_AFFINITY_AFTER) == w,
          "the carets at both ends");
    /* wrapped at 200 px */
    fdk_paragraph_set_width(p, 200 * 64);
    int n = fdk_paragraph_line_count(p);
    CHECK(n >= 2 && n <= 4, "200 px wraps the pangram into 2 to 4 lines, got %d", n);
    int top = 0, at = 0;
    bool ok = true;
    for (int i = 0; i < n; i++) {
        if (!fdk_paragraph_line(p, i, &li)) {
            ok = false;
            break;
        }
        if (li.start != at || li.end <= li.start || li.width > 200 * 64 || li.y != top ||
            li.x != 0 || li.height != lh)
            ok = false;
        /* a line breaks at a space; the space is no line's */
        if (li.end < (int)strlen(pangram) && pangram[li.end] != ' ')
            ok = false;
        at = li.end;
        while (at < (int)strlen(pangram) && pangram[at] == ' ')
            at++;
        top += lh;
    }
    CHECK(ok, "wrapped lines: contiguous, within the width, stacked");
    CHECK(at == (int)strlen(pangram), "the lines cover the text, stopped at %d", at);
    CHECK(fdk_paragraph_height_266(p) == n * lh, "the height is the lines'");
    CHECK(fdk_paragraph_width_266(p) <= 200 * 64, "the width stays within the wrap width");
    CHECK(!fdk_paragraph_ellipsized(p), "no limit: not ellipsized");
    /* a width that fits everything on one line */
    fdk_paragraph_set_width(p, w + 64);
    CHECK(fdk_paragraph_line_count(p) == 1, "a width beyond the text: one line");
    /* a long word is cut where it stops fitting */
    fdk_paragraph *q = fdk_paragraph_create("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                                            -1);
    fdk_paragraph_set_font(q, sans);
    fdk_paragraph_set_width(q, 100 * 64);
    int m = fdk_paragraph_line_count(q);
    CHECK(m >= 3, "an unbreakable word is cut into lines, got %d", m);
    bool within = true;
    for (int i = 0; i < m; i++) {
        CHECK(fdk_paragraph_line(q, i, &li), "cut line %d", i);
        if (li.width > 100 * 64)
            within = false;
        if (i + 1 < m && li.end - li.start < 1)
            within = false;
    }
    CHECK(within, "every cut piece fits the width");
    CHECK(fdk_paragraph_line(q, m - 1, &li) && li.end == 40, "the cut lines cover the word");
    fdk_paragraph_destroy(q);
    /* a cut fills its line: the fl ligature's glyph is shared by two
     * letters and counts once (it used to count twice, cutting such words
     * short). Qt cuts this word at the same letters in a 100 px column */
    fdk_font *small = fdk_font_load_px(SANS, 0, 16);
    static const char flocci[] = "floccinaucinihilipilification";
    fdk_paragraph *lg = fdk_paragraph_create(flocci, -1);
    fdk_paragraph_set_font(lg, small);
    fdk_paragraph_set_width(lg, 100 * 64);
    CHECK(fdk_paragraph_line_count(lg) == 3, "the word with the ligature takes 3 lines (%d)",
          fdk_paragraph_line_count(lg));
    static const int pieces[] = { 13, 15, 1 };
    int piece_at = 0;
    for (int i = 0; i < 3 && i < fdk_paragraph_line_count(lg); i++) {
        CHECK(fdk_paragraph_line(lg, i, &li) && li.start == piece_at &&
                  li.end - li.start == pieces[i],
              "piece %d is %d letters from %d (%d and %d expected)", i, li.end - li.start,
              li.start, pieces[i], piece_at);
        /* the piece fits; one more letter would not */
        char buf[64];
        int n = pieces[i];
        memcpy(buf, flocci + piece_at, (size_t)n);
        buf[n] = flocci[piece_at + n]; /* 0 after the last piece */
        buf[n + 1] = 0;
        CHECK(li.width <= 100 * 64 &&
                  (i == 2 || fdk_text_width_266(small, buf, -1) > 100 * 64),
              "piece %d fills its line (%.1f px; with one more letter %.1f)", i, li.width / 64.0,
              fdk_text_width_266(small, buf, -1) / 64.0);
        piece_at += pieces[i];
    }
    CHECK(piece_at == (int)strlen(flocci), "the pieces cover the word");
    /* the ellipsis cut of a line with ligatures is as long as fits too */
    fdk_paragraph_set_max_lines(lg, 1);
    fdk_paragraph_set_ellipsis(lg, "\xE2\x80\xA6");
    CHECK(fdk_paragraph_ellipsized(lg) && fdk_paragraph_line(lg, 0, &li) && li.end > 0 &&
              li.end < (int)strlen(flocci),
          "the word is ellipsized after %d letters", li.end);
    {
        /* the kept letters with the ellipsis fit; one more letter does not */
        char buf[64];
        int n = li.end;
        memcpy(buf, flocci, (size_t)n);
        strcpy(buf + n, "\xE2\x80\xA6");
        int fits = fdk_text_width_266(small, buf, -1);
        buf[n] = flocci[n];
        strcpy(buf + n + 1, "\xE2\x80\xA6");
        CHECK(fits <= 100 * 64 && fdk_text_width_266(small, buf, -1) > 100 * 64,
              "the ellipsis keeps %d letters: %d and %d against %d", n, fits,
              fdk_text_width_266(small, buf, -1), 100 * 64);
    }
    fdk_paragraph_destroy(lg);
    fdk_font_destroy(small);
    /* the indent of the first line */
    fdk_paragraph_set_width(p, 200 * 64);
    fdk_paragraph_set_indent(p, 30 * 64);
    CHECK(fdk_paragraph_line(p, 0, &li) && li.x == 30 * 64, "the first line is indented");
    CHECK(fdk_paragraph_line(p, 1, &li) && li.x == 0, "the others are not");
    CHECK(fdk_paragraph_line(p, 0, &li) && li.width <= 170 * 64, "the indent takes room");
    fdk_paragraph_set_indent(p, 0);
    /* a line height of the paragraph's own */
    fdk_paragraph_set_line_height(p, 40 * 64);
    CHECK(fdk_paragraph_height_266(p) == n * 40 * 64, "the set line height");
    CHECK(fdk_paragraph_line(p, 0, &li) && li.ascent > fdk_font_ascent_266(sans) &&
          li.height == 40 * 64, "the leading goes above and below");
    fdk_paragraph_destroy(p);
}

/* ---- alignment --------------------------------------------------------- */

static void test_alignment(void)
{
    const char *t = "Hello";
    int w = fdk_text_width_266(sans, t, -1);
    fdk_paragraph *p = fdk_paragraph_create(t, -1);
    fdk_paragraph_set_font(p, sans);
    fdk_paragraph_set_width(p, 300 * 64);
    fdk_line_info li;
    CHECK(fdk_paragraph_line(p, 0, &li) && li.x == 0 && li.width == w, "start: at the left");
    fdk_paragraph_set_align(p, FDK_TEXT_ALIGN_CENTER);
    CHECK(fdk_paragraph_line(p, 0, &li) && li.x == (300 * 64 - w) / 2, "centered");
    CHECK(caret_x(p, 0, FDK_AFFINITY_AFTER) == (300 * 64 - w) / 2, "the caret follows");
    fdk_paragraph_set_align(p, FDK_TEXT_ALIGN_END);
    CHECK(fdk_paragraph_line(p, 0, &li) && li.x == 300 * 64 - w, "end: at the right");
    fdk_rect_266 cr;
    CHECK(fdk_paragraph_caret_rect(p, 5, FDK_AFFINITY_AFTER, &cr) && cr.x == 300 * 64,
          "the last caret is at the width");
    fdk_paragraph_set_align(p, FDK_TEXT_ALIGN_JUSTIFY);
    CHECK(fdk_paragraph_line(p, 0, &li) && li.x == 0 && li.width == w,
          "a single line is not justified");
    fdk_paragraph_destroy(p);
    /* a right-to-left paragraph starts at the right */
    p = fdk_paragraph_create(ARABIC_WORD " 123", -1);
    fdk_paragraph_set_font(p, sans);
    fdk_paragraph_set_width(p, 300 * 64);
    CHECK(fdk_paragraph_line(p, 0, &li) && li.x == 300 * 64 - li.width && li.x > 200 * 64,
          "RTL base: start is the right edge (%d, %d)", li.x, li.width);
    fdk_paragraph_set_direction(p, FDK_TEXT_LTR);
    CHECK(fdk_paragraph_line(p, 0, &li) && li.x == 0, "an LTR base starts at the left");
    fdk_paragraph_set_align(p, FDK_TEXT_ALIGN_END);
    fdk_paragraph_set_direction(p, FDK_TEXT_RTL);
    CHECK(fdk_paragraph_line(p, 0, &li) && li.x == 0, "RTL base: end is the left edge");
    fdk_paragraph_destroy(p);
}

static void test_justification(void)
{
    static const char t[] = "aaa bbb ccc ddd eee fff ggg hhh iii jjj kkk lll mmm nnn ooo ppp";
    fdk_paragraph *p = fdk_paragraph_create(t, -1);
    fdk_paragraph_set_font(p, sans);
    fdk_paragraph_set_width(p, 220 * 64);
    fdk_paragraph_set_align(p, FDK_TEXT_ALIGN_JUSTIFY);
    int n = fdk_paragraph_line_count(p);
    CHECK(n >= 2, "justified lines, got %d", n);
    fdk_line_info li;
    for (int i = 0; i < n; i++) {
        CHECK(fdk_paragraph_line(p, i, &li), "justified line %d", i);
        if (i + 1 < n)
            CHECK(li.width == 220 * 64, "line %d fills the width: %d", i, li.width);
        else
            CHECK(li.width < 220 * 64, "the last line is not stretched: %d", li.width);
    }
    /* the spaces carry the slack: the caret after the first space of a
     * full line is further than the text's own width */
    CHECK(fdk_paragraph_line(p, 0, &li) && li.start == 0, "the first line starts the text");
    int plain = fdk_text_width_266(sans, "aaa ", 4);
    CHECK(caret_x(p, 4, FDK_AFFINITY_AFTER) > plain, "the first space is wider: %d > %d",
          caret_x(p, 4, FDK_AFFINITY_AFTER), plain);
    /* the last line's spaces are not: its second word measures as text */
    fdk_paragraph_line(p, n - 1, &li);
    int at = li.start + 4;
    if (at + 4 <= li.end) {
        fdk_rect_266 a, b;
        fdk_paragraph_caret_rect(p, at, FDK_AFFINITY_AFTER, &a);
        fdk_paragraph_caret_rect(p, at + 4, FDK_AFFINITY_AFTER, &b);
        char piece[5];
        memcpy(piece, t + at, 4);
        CHECK(b.x - a.x == fdk_text_width_266(sans, piece, 4),
              "the last line keeps its spaces: %d vs %d", b.x - a.x,
              fdk_text_width_266(sans, piece, 4));
    }
    /* the ink reaches both edges of a justified line */
    fdk_canvas *cv = fdk_canvas_create(240, n * 40 + 20);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    int top, bottom, left, right;
    CHECK(ink_bounds(cv, 0, 0, 240, 50, &top, &bottom, &left, &right), "ink on the canvas");
    CHECK(left >= 9 && left <= 11 && right >= 228 && right <= 231,
          "the first line spans the width: %d..%d", left, right);
    fdk_canvas_destroy(cv);
    fdk_paragraph_destroy(p);
}

/* ---- bidi order and caret affinity ------------------------------------- */

/* "ab رجل cd": a0 b1 sp2 ر3-5 ج5-7 ل7-9 sp9 c10 d11. The word shows as
 * ل ج ر from the left; its carets: 3 and 9 share the left edge, 3 and
 * 9 the right one. */
static void test_bidi(void)
{
    const char *t = "ab " ARABIC_WORD " cd";
    fdk_paragraph *p = fdk_paragraph_create(t, -1);
    fdk_paragraph_set_font(p, sans);
    int len = (int)strlen(t);
    CHECK(len == 12, "the test text's length");
    int x_left = caret_x(p, 9, FDK_AFFINITY_AFTER);
    int x_right = caret_x(p, 3, FDK_AFFINITY_BEFORE);
    CHECK(x_left == caret_x(p, 3, FDK_AFFINITY_AFTER), "the run's left edge is 3 after and 9 after");
    CHECK(x_right == caret_x(p, 9, FDK_AFFINITY_BEFORE), "the run's right edge is 3 before and 9 before");
    CHECK(x_left < x_right, "the run has a width");
    CHECK(caret_x(p, 9, FDK_AFFINITY_AFTER) < caret_x(p, 3, FDK_AFFINITY_BEFORE),
          "9 after is left of 3 before");
    CHECK(caret_x(p, 5, FDK_AFFINITY_AFTER) > x_left && caret_x(p, 5, FDK_AFFINITY_AFTER) < x_right,
          "a caret inside the run is between its edges");
    /* moving right completes the glyph on the left, moving left enters
     * the glyph on the right: each step is one visual place, and the
     * Arabic word is walked backwards going right */
    static const int right_seq[] = { 1, 2, 3, 7, 5, 3, 10, 11, 12 };
    static const int right_aff[] = { 0, 0, 0, 1, 1, 1, 0, 0, 0 };
    int b = 0;
    fdk_caret_affinity af = FDK_AFFINITY_AFTER;
    for (size_t i = 0; i < sizeof right_seq / sizeof right_seq[0]; i++) {
        b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_RIGHT, &af);
        CHECK(b == right_seq[i] && (int)af == right_aff[i], "right step %zu: %d/%d, expected %d/%d",
              i, b, (int)af, right_seq[i], right_aff[i]);
    }
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_RIGHT, &af);
    CHECK(b == 12, "right past the end stays");
    static const int left_seq[] = { 11, 10, 9, 5, 7, 9, 2, 1, 0 };
    for (size_t i = 0; i < sizeof left_seq / sizeof left_seq[0]; i++) {
        b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_LEFT, &af);
        CHECK(b == left_seq[i], "left step %zu: %d, expected %d", i, b, left_seq[i]);
    }
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_LEFT, &af);
    CHECK(b == 0, "left past the start stays");
    /* the line's visual ends */
    CHECK(fdk_paragraph_move_caret(p, 7, FDK_AFFINITY_AFTER, FDK_MOVE_LINE_START, NULL) == 0,
          "the line's visual start");
    CHECK(fdk_paragraph_move_caret(p, 7, FDK_AFFINITY_AFTER, FDK_MOVE_LINE_END, NULL) == 12,
          "the line's visual end");
    /* hit tests: the middle of the run lands on an Arabic boundary; at
     * a place two carets share, the base direction's side is taken (a
     * typed Latin character lands where the caret is drawn) */
    int hit = fdk_paragraph_hit_test(p, (x_left + x_right) / 2, 20 * 64, &af);
    CHECK(hit == 7, "the run's middle is between its glyphs: %d", hit);
    hit = fdk_paragraph_hit_test(p, x_left + 1, 20 * 64, &af);
    CHECK(hit == 3 && af == FDK_AFFINITY_AFTER, "left of the run is after the space: %d", hit);
    hit = fdk_paragraph_hit_test(p, x_right - 1, 20 * 64, &af);
    CHECK(hit == 9 && af == FDK_AFFINITY_BEFORE, "right of the run is before the space: %d", hit);
    hit = fdk_paragraph_hit_test(p, x_right + 10 * 64, 20 * 64, &af);
    CHECK(hit == 10, "right of the run's space: %d", hit);
    /* selection boxes: the whole word is one box; a part of it leaves
     * a gap */
    fdk_rect_266 r[8];
    CHECK(fdk_paragraph_selection_rects(p, 3, 9, r, 8) == 1 && r[0].x == x_left &&
          r[0].w == x_right - x_left && r[0].h == fdk_font_line_height_266(sans),
          "the Arabic word's box");
    CHECK(fdk_paragraph_selection_rects(p, 0, 12, r, 8) == 1 && r[0].x == 0 &&
          r[0].w == caret_x(p, 12, FDK_AFFINITY_AFTER),
          "the whole line is one box");
    CHECK(fdk_paragraph_selection_rects(p, 0, 7, r, 8) == 2 && r[0].x == 0 &&
          r[0].w == x_left && r[1].x == caret_x(p, 7, FDK_AFFINITY_AFTER) &&
          r[1].x + r[1].w == x_right,
          "the first two letters leave a gap");
    CHECK(fdk_paragraph_selection_rects(p, 0, 7, r, 1) == 2, "the count beyond the capacity");
    CHECK(fdk_paragraph_selection_rects(p, 7, 0, r, 8) == 2, "a reversed range is sorted");
    /* a range over two lines gives a box per line */
    fdk_paragraph *q = fdk_paragraph_create("ab " ARABIC_WORD " cd\nnext line", -1);
    fdk_paragraph_set_font(q, sans);
    CHECK(fdk_paragraph_selection_rects(q, 0, 25, r, 8) == 2, "two lines, two boxes");
    fdk_paragraph_destroy(q);
    fdk_paragraph_destroy(p);
    /* a paragraph of only Arabic text has an RTL base: the line starts
     * at the right edge */
    p = fdk_paragraph_create(ARABIC_WORD, -1);
    fdk_paragraph_set_font(p, sans);
    fdk_paragraph_set_width(p, 200 * 64);
    fdk_line_info li;
    CHECK(fdk_paragraph_line(p, 0, &li) && li.x == 200 * 64 - li.width,
          "an Arabic paragraph is right aligned");
    CHECK(caret_x(p, 0, FDK_AFFINITY_AFTER) == 200 * 64, "its start caret is at the right");
    fdk_paragraph_destroy(p);
}

/* ---- hit tests --------------------------------------------------------- */

static void test_hit_test(void)
{
    const char *t = "The quick brown fox";
    fdk_paragraph *p = fdk_paragraph_create(t, -1);
    fdk_paragraph_set_font(p, sans);
    fdk_paragraph_set_width(p, 120 * 64);
    int n = fdk_paragraph_line_count(p);
    CHECK(n >= 2, "two lines or more, got %d", n);
    fdk_caret_affinity af;
    /* before the first line and after the last */
    CHECK(fdk_paragraph_hit_test(p, 0, -10 * 64, &af) == 0 && af == FDK_AFFINITY_BEFORE,
          "above: the start");
    CHECK(fdk_paragraph_hit_test(p, 0, fdk_paragraph_height_266(p) + 64, &af) ==
              (int)strlen(t) && af == FDK_AFFINITY_AFTER,
          "below: the end");
    CHECK(fdk_paragraph_hit_test(p, -64, 10 * 64, &af) == 0, "left of every caret");
    /* every caret's own position hits back to it, and a point just
     * right of it is still nearer to it than the next caret */
    fdk_line_info li;
    for (int i = 0; i < n; i++) {
        CHECK(fdk_paragraph_line(p, i, &li), "hit line %d", i);
        for (int b = li.start; b <= li.end; b++) {
            fdk_rect_266 r;
            if (!fdk_paragraph_caret_rect(p, b, FDK_AFFINITY_AFTER, &r))
                continue;
            int got = fdk_paragraph_hit_test(p, r.x, li.y + li.height / 2, &af);
            CHECK(got == b, "caret %d on line %d hits back: got %d", b, i, got);
            got = fdk_paragraph_hit_test(p, r.x + 64, li.y + li.height / 2, &af);
            CHECK(got == b || abs(caret_x(p, got, af) - r.x) <= 2 * 64,
                  "a pixel right of caret %d (line %d) is near it: got %d", b, i, got);
        }
        /* the line's vertical middle, left and right ends */
        int got = fdk_paragraph_hit_test(p, 0, li.y + li.height / 2, &af);
        CHECK(got == li.start, "the line's left end is its start: %d", got);
        got = fdk_paragraph_hit_test(p, li.x + li.width + 64, li.y + li.height / 2, &af);
        CHECK(got == li.end, "the line's right end is its end: %d", got);
    }
    fdk_paragraph_destroy(p);
}

/* ---- selection boxes --------------------------------------------------- */

static void test_selection(void)
{
    const char *t = "The quick brown fox jumps over the lazy dog";
    fdk_paragraph *p = fdk_paragraph_create(t, -1);
    fdk_paragraph_set_font(p, sans);
    fdk_paragraph_set_width(p, 120 * 64);
    int n = fdk_paragraph_line_count(p), len = (int)strlen(t);
    CHECK(n >= 3, "three lines or more, got %d", n);
    fdk_rect_266 r[16];
    int cnt = fdk_paragraph_selection_rects(p, 0, len, r, 16);
    CHECK(cnt == n, "the whole text: a box per line (%d vs %d)", cnt, n);
    fdk_line_info li;
    for (int i = 0; i < n && i < 16; i++) {
        CHECK(fdk_paragraph_line(p, i, &li), "selection line %d", i);
        CHECK(r[i].y == li.y && r[i].h == li.height, "box %d is the line's height", i);
        CHECK(r[i].x == li.x, "box %d starts with the line", i);
        if (i + 1 < n)
            CHECK(r[i].x + r[i].w == li.x + li.width, "box %d spans the line", i);
        else
            CHECK(r[i].x + r[i].w == caret_x(p, len, FDK_AFFINITY_AFTER), "the last box ends at the text's end");
    }
    /* a range inside one line */
    CHECK(fdk_paragraph_line(p, 0, &li), "the first line");
    int a = li.start + 2, b = li.end - 2;
    cnt = fdk_paragraph_selection_rects(p, a, b, r, 16);
    CHECK(cnt == 1 && r[0].x == caret_x(p, a, FDK_AFFINITY_AFTER) &&
          r[0].x + r[0].w == caret_x(p, b, FDK_AFFINITY_AFTER) && r[0].y == li.y,
          "a range on one line is one box between its carets");
    /* a range over two lines: two boxes, each to its line's ends */
    CHECK(fdk_paragraph_line(p, 1, &li), "the second line");
    cnt = fdk_paragraph_selection_rects(p, a, li.start + 3, r, 16);
    CHECK(cnt == 2 && r[0].x == caret_x(p, a, FDK_AFFINITY_AFTER) &&
          r[1].x + r[1].w == caret_x(p, li.start + 3, FDK_AFFINITY_AFTER) &&
          r[1].y == li.y && r[0].y < r[1].y,
          "a range over two lines is two boxes");
    /* an empty range has no box; the caret rectangle is one pixel wide */
    CHECK(fdk_paragraph_selection_rects(p, 5, 5, r, 16) == 0, "an empty range has no box");
    fdk_rect_266 c;
    CHECK(fdk_paragraph_caret_rect(p, 5, FDK_AFFINITY_AFTER, &c) && c.w == 64 &&
          c.x == caret_x(p, 5, FDK_AFFINITY_AFTER) && c.h == fdk_font_line_height_266(sans),
          "the caret rectangle");
    CHECK(fdk_paragraph_caret_rect(p, 5, FDK_AFFINITY_AFTER, &c) && c.y == 0,
          "the caret's top is its line's");
    CHECK(fdk_paragraph_caret_rect(p, li.start + 3, FDK_AFFINITY_AFTER, &c) && c.y == li.y,
          "a caret on the second line");
    /* the capacity: fewer boxes written than the range has */
    cnt = fdk_paragraph_selection_rects(p, 0, len, r, 1);
    CHECK(cnt == n && r[0].y == 0, "one box written, the count still told");
    /* clamped and reversed ranges */
    CHECK(fdk_paragraph_selection_rects(p, -5, len + 5, r, 16) == n, "clamped to the text");
    CHECK(fdk_paragraph_selection_rects(p, len, 0, r, 16) == n, "reversed");
    fdk_paragraph_destroy(p);
}

/* ---- caret movement ---------------------------------------------------- */

static void test_movement(void)
{
    /* the same word on both lines: moving down keeps the x */
    fdk_paragraph *p = fdk_paragraph_create("abcd abcd", -1);
    fdk_paragraph_set_font(p, sans);
    fdk_paragraph_set_width(p, fdk_text_width_266(sans, "abcd", 4) + 2 * 64);
    CHECK(fdk_paragraph_line_count(p) == 2, "two lines of one word");
    fdk_caret_affinity af = FDK_AFFINITY_AFTER;
    CHECK(fdk_paragraph_move_caret(p, 2, af, FDK_MOVE_DOWN, &af) == 7, "down keeps the x");
    CHECK(fdk_paragraph_move_caret(p, 7, af, FDK_MOVE_UP, &af) == 2, "up keeps the x");
    CHECK(fdk_paragraph_move_caret(p, 2, af, FDK_MOVE_UP, &af) == 2, "up from the first line stays");
    CHECK(fdk_paragraph_move_caret(p, 7, af, FDK_MOVE_DOWN, &af) == 7, "down from the last stays");
    CHECK(fdk_paragraph_move_caret(p, 0, af, FDK_MOVE_RIGHT, &af) == 1, "right");
    CHECK(fdk_paragraph_move_caret(p, 1, af, FDK_MOVE_LEFT, &af) == 0, "left");
    CHECK(fdk_paragraph_move_caret(p, 0, af, FDK_MOVE_RIGHT, &af) == 1, "right from the start");
    CHECK(fdk_paragraph_move_caret(p, 3, af, FDK_MOVE_RIGHT, &af) == 4,
          "right to the line's end (after its last character)");
    CHECK(fdk_paragraph_move_caret(p, 4, af, FDK_MOVE_RIGHT, &af) == 5,
          "right over the line's end goes to the next line's start");
    CHECK(fdk_paragraph_move_caret(p, 5, af, FDK_MOVE_LEFT, &af) == 4,
          "left over a line's start goes to the previous line's end");
    CHECK(fdk_paragraph_move_caret(p, 4, af, FDK_MOVE_LEFT, &af) == 3, "left from the line's end");
    CHECK(fdk_paragraph_move_caret(p, 5, af, FDK_MOVE_LINE_END, &af) == 9, "the line's end");
    CHECK(fdk_paragraph_move_caret(p, 5, af, FDK_MOVE_LINE_START, &af) == 5, "the line's start");
    CHECK(fdk_paragraph_move_caret(p, 5, af, FDK_MOVE_START, &af) == 0, "the start");
    CHECK(fdk_paragraph_move_caret(p, 5, af, FDK_MOVE_END, &af) == 9, "the end");
    /* a byte inside a character goes to its line's nearest caret */
    CHECK(fdk_paragraph_move_caret(p, 100, af, FDK_MOVE_LEFT, &af) == -1, "past the end: -1");
    fdk_paragraph_destroy(p);
    /* graphemes: a combining mark stays with its base */
    p = fdk_paragraph_create("e\xCC\x81x", -1);
    fdk_paragraph_set_font(p, sans);
    af = FDK_AFFINITY_AFTER;
    CHECK(fdk_paragraph_move_caret(p, 0, af, FDK_MOVE_CHAR_FORWARD, &af) == 3,
          "forward over a combining mark");
    CHECK(fdk_paragraph_move_caret(p, 3, af, FDK_MOVE_CHAR_BACKWARD, &af) == 0,
          "backward over a combining mark");
    CHECK(fdk_paragraph_move_caret(p, 0, af, FDK_MOVE_RIGHT, &af) == 3,
          "right over a combining mark");
    CHECK(fdk_paragraph_move_caret(p, 3, af, FDK_MOVE_RIGHT, &af) == 4, "right over x");
    CHECK(fdk_paragraph_move_caret(p, 4, af, FDK_MOVE_CHAR_FORWARD, &af) == 4, "forward at the end stays");
    CHECK(fdk_paragraph_move_caret(p, 0, af, FDK_MOVE_CHAR_BACKWARD, &af) == 0, "backward at the start stays");
    fdk_paragraph_destroy(p);
    /* words */
    p = fdk_paragraph_create("one two, three  four", -1);
    fdk_paragraph_set_font(p, sans);
    af = FDK_AFFINITY_AFTER;
    int b = fdk_paragraph_move_caret(p, 0, af, FDK_MOVE_WORD_RIGHT, &af);
    CHECK(b == 4, "word right from the start: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_RIGHT, &af);
    CHECK(b == 7, "word right stops at the comma: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_RIGHT, &af);
    CHECK(b == 9, "word right over the comma: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_RIGHT, &af);
    CHECK(b == 16, "word right: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_RIGHT, &af);
    CHECK(b == 20, "word right over two spaces: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_RIGHT, &af);
    CHECK(b == 20, "word right at the end stays: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_LEFT, &af);
    CHECK(b == 16, "word left: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_LEFT, &af);
    CHECK(b == 9, "word left to a word's start: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_LEFT, &af);
    CHECK(b == 7, "word left stops at the comma: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_LEFT, &af);
    CHECK(b == 4, "word left: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_LEFT, &af);
    CHECK(b == 0, "word left to the start: %d", b);
    b = fdk_paragraph_move_caret(p, b, af, FDK_MOVE_WORD_LEFT, &af);
    CHECK(b == 0, "word left at the start stays: %d", b);
    fdk_paragraph_destroy(p);
}

/* ---- tab stops --------------------------------------------------------- */

static void test_tabs(void)
{
    fdk_paragraph *p = fdk_paragraph_create("a\tb", -1);
    fdk_paragraph_set_font(p, sans);
    int wa = fdk_text_width_266(sans, "a", 1);
    /* without stops: a grid of 8 spaces */
    int sp = fdk_text_width_266(sans, " ", 1);
    int grid = sp * 8;
    CHECK(caret_x(p, 1, FDK_AFFINITY_AFTER) == wa, "the caret before the tab");
    CHECK(caret_x(p, 2, FDK_AFFINITY_AFTER) == grid, "the tab advances to the grid: %d vs %d",
          caret_x(p, 2, FDK_AFFINITY_AFTER), grid);
    /* a left stop */
    CHECK(fdk_paragraph_add_tab_stop(p, 100 * 64, FDK_TAB_LEFT) == 0, "a left stop");
    CHECK(caret_x(p, 2, FDK_AFFINITY_AFTER) == 100 * 64, "the tab advances to the stop");
    CHECK(fdk_paragraph_width_266(p) == 100 * 64 + fdk_text_width_266(sans, "b", 1),
          "the line ends after the stop");
    /* a right stop: the text after the tab ends at the stop */
    fdk_paragraph_clear_tabs(p);
    CHECK(fdk_paragraph_add_tab_stop(p, 100 * 64, FDK_TAB_RIGHT) == 0, "a right stop");
    int wb = fdk_text_width_266(sans, "bb", 2);
    fdk_paragraph *q = fdk_paragraph_create("a\tbb", -1);
    fdk_paragraph_set_font(q, sans);
    CHECK(fdk_paragraph_add_tab_stop(q, 100 * 64, FDK_TAB_RIGHT) == 0, "a right stop");
    CHECK(caret_x(q, 2, FDK_AFFINITY_AFTER) == 100 * 64 - wb, "the text after a right stop ends there");
    CHECK(caret_x(q, 4, FDK_AFFINITY_AFTER) == 100 * 64, "its end is the stop");
    CHECK(caret_x(q, 1, FDK_AFFINITY_AFTER) == wa, "the caret before the tab is unchanged");
    /* a center stop */
    fdk_paragraph_destroy(q);
    q = fdk_paragraph_create("a\tbb", -1);
    fdk_paragraph_set_font(q, sans);
    CHECK(fdk_paragraph_add_tab_stop(q, 100 * 64, FDK_TAB_CENTER) == 0, "a center stop");
    CHECK(caret_x(q, 2, FDK_AFFINITY_AFTER) == 100 * 64 - wb / 2, "centered text starts half way before");
    CHECK(caret_x(q, 4, FDK_AFFINITY_AFTER) == 100 * 64 + wb / 2, "and ends half way after");
    /* several tabs walk the stops */
    fdk_paragraph_destroy(q);
    q = fdk_paragraph_create("a\tb\tc", -1);
    fdk_paragraph_set_font(q, sans);
    fdk_paragraph_add_tab_stop(q, 50 * 64, FDK_TAB_LEFT);
    fdk_paragraph_add_tab_stop(q, 80 * 64, FDK_TAB_LEFT);
    CHECK(caret_x(q, 2, FDK_AFFINITY_AFTER) == 50 * 64, "the first stop");
    CHECK(caret_x(q, 4, FDK_AFFINITY_AFTER) == 80 * 64, "the second stop");
    /* a tab past the last stop: the grid from there */
    fdk_paragraph_destroy(q);
    q = fdk_paragraph_create("a\tb\tc\td", -1);
    fdk_paragraph_set_font(q, sans);
    fdk_paragraph_add_tab_stop(q, 50 * 64, FDK_TAB_LEFT);
    fdk_paragraph_add_tab_stop(q, 80 * 64, FDK_TAB_LEFT);
    int x6 = caret_x(q, 6, FDK_AFFINITY_AFTER);
    CHECK(x6 > 80 * 64, "past the last stop the tab still advances: %d", x6);
    /* the tab's box in a selection */
    fdk_rect_266 r[4];
    CHECK(fdk_paragraph_selection_rects(p, 0, 3, r, 4) == 1 && r[0].x == 0 &&
          r[0].x + r[0].w == caret_x(p, 3, FDK_AFFINITY_AFTER),
          "a selection over a tab spans it");
    fdk_paragraph_destroy(q);
    fdk_paragraph_destroy(p);
}

/* ---- elision ----------------------------------------------------------- */

static void test_elision(void)
{
    const char *t = "The quick brown fox jumps over the lazy dog";
    fdk_paragraph *p = fdk_paragraph_create(t, -1);
    fdk_paragraph_set_font(p, sans);
    fdk_paragraph_set_width(p, 120 * 64);
    int full = fdk_paragraph_line_count(p);
    CHECK(full >= 3, "the full text has three lines or more, got %d", full);
    fdk_paragraph_set_max_lines(p, 2);
    CHECK(fdk_paragraph_line_count(p) == 2, "two lines kept");
    CHECK(fdk_paragraph_ellipsized(p), "the paragraph is ellipsized");
    fdk_line_info li;
    CHECK(fdk_paragraph_line(p, 1, &li) && li.end < (int)strlen(t) && li.end > li.start,
          "the last line ends early: %d", li.end);
    CHECK(li.width <= 120 * 64, "the ellipsis fits the width: %d", li.width);
    /* the cut is at a word boundary and the text before it is intact */
    CHECK(t[li.end] == ' ', "the cut is at a space (%d)", li.end);
    /* the kept lines are the full layout's first lines */
    fdk_paragraph *q = fdk_paragraph_create(t, -1);
    fdk_paragraph_set_font(q, sans);
    fdk_paragraph_set_width(q, 120 * 64);
    fdk_line_info a, b;
    CHECK(fdk_paragraph_line(p, 0, &a) && fdk_paragraph_line(q, 0, &b) && a.end == b.end,
          "the first line is unchanged");
    fdk_paragraph_destroy(q);
    /* a custom ellipsis */
    fdk_paragraph_set_ellipsis(p, "...");
    CHECK(fdk_paragraph_ellipsized(p) && fdk_paragraph_line(p, 1, &li) && li.end <= (int)strlen(t),
          "a custom ellipsis");
    /* no limit: the whole text */
    fdk_paragraph_set_max_lines(p, 0);
    CHECK(fdk_paragraph_line_count(p) == full && !fdk_paragraph_ellipsized(p),
          "without a limit every line stays");
    /* a limit beyond the text */
    fdk_paragraph_set_max_lines(p, 10);
    CHECK(!fdk_paragraph_ellipsized(p), "a limit beyond the text does nothing");
    /* one line: the whole text is cut to fit with the ellipsis */
    fdk_paragraph_set_max_lines(p, 1);
    CHECK(fdk_paragraph_line_count(p) == 1 && fdk_paragraph_ellipsized(p), "one line");
    CHECK(fdk_paragraph_line(p, 0, &li) && li.end > 0 && li.width <= 120 * 64,
          "the first line with an ellipsis fits");
    CHECK(fdk_paragraph_move_caret(p, 0, FDK_AFFINITY_AFTER, FDK_MOVE_LINE_END, NULL) == li.end,
          "the caret stops at the cut");
    fdk_paragraph_destroy(p);
    /* a text that does not need elision */
    p = fdk_paragraph_create("short", -1);
    fdk_paragraph_set_font(p, sans);
    fdk_paragraph_set_max_lines(p, 3);
    CHECK(!fdk_paragraph_ellipsized(p), "a short text is not ellipsized");
    fdk_paragraph_destroy(p);
}

/* ---- line breaks ------------------------------------------------------- */

static void test_breaks(void)
{
    fdk_paragraph *p = fdk_paragraph_create("a\nb\r\nc\xE2\x80\xA8" "d", -1);
    fdk_paragraph_set_font(p, sans);
    CHECK(fdk_paragraph_line_count(p) == 4, "four lines by LF, CRLF and U+2028, got %d",
          fdk_paragraph_line_count(p));
    fdk_line_info li;
    static const int starts[] = { 0, 2, 5, 9 }, ends[] = { 1, 3, 6, 10 };
    for (int i = 0; i < 4; i++) {
        CHECK(fdk_paragraph_line(p, i, &li) && li.start == starts[i] && li.end == ends[i],
              "line %d is %d..%d", i, starts[i], ends[i]);
    }
    CHECK(fdk_paragraph_caret_line(p, 2) == 1, "the offset after a break is the next line's");
    CHECK(fdk_paragraph_caret_line(p, 1) == 0, "the break's own offset is its line's");
    CHECK(fdk_paragraph_caret_line(p, 10) == 3, "the end is on the last line");
    /* a trailing break makes an empty last line */
    fdk_paragraph *q = fdk_paragraph_create("ab\n", -1);
    fdk_paragraph_set_font(q, sans);
    CHECK(fdk_paragraph_line_count(q) == 2, "a trailing break adds an empty line, got %d",
          fdk_paragraph_line_count(q));
    CHECK(fdk_paragraph_line(q, 1, &li) && li.start == 3 && li.end == 3 && li.width == 0,
          "the empty line");
    CHECK(caret_x(q, 3, FDK_AFFINITY_AFTER) == 0, "the caret of the empty line");
    CHECK(fdk_paragraph_selection_rects(q, 3, 3, (fdk_rect_266[1]){ 0 }, 1) == 1,
          "the empty line's caret box");
    fdk_paragraph_destroy(q);
    /* an empty paragraph */
    q = fdk_paragraph_create("", 0);
    fdk_paragraph_set_font(q, sans);
    CHECK(fdk_paragraph_line_count(q) == 1 && fdk_paragraph_width_266(q) == 0 &&
          fdk_paragraph_height_266(q) == fdk_font_line_height_266(sans),
          "an empty paragraph is one empty line");
    CHECK(fdk_paragraph_hit_test(q, 0, 0, NULL) == 0 && caret_x(q, 0, FDK_AFFINITY_AFTER) == 0,
          "its caret");
    fdk_paragraph_destroy(q);
    /* breaking rules: no break before a full stop, after a hyphen yes */
    q = fdk_paragraph_create("ab. cd", -1);
    fdk_paragraph_set_font(q, sans);
    fdk_paragraph_set_width(q, fdk_text_width_266(sans, "ab. ", 4) + 64);
    CHECK(fdk_paragraph_line_count(q) == 2, "a break after the space, got %d",
          fdk_paragraph_line_count(q));
    CHECK(fdk_paragraph_line(q, 0, &li) && li.end == 3, "the full stop stays with its word: %d",
          li.end);
    fdk_paragraph_destroy(q);
    q = fdk_paragraph_create("ab-cd", -1);
    fdk_paragraph_set_font(q, sans);
    fdk_paragraph_set_width(q, fdk_text_width_266(sans, "ab-", 3) + 64);
    CHECK(fdk_paragraph_line_count(q) == 2, "a break after a hyphen, got %d",
          fdk_paragraph_line_count(q));
    CHECK(fdk_paragraph_line(q, 0, &li) && li.end == 3, "after the hyphen: %d", li.end);
    /* the small kana: a line may start before them only with the flag */
    fdk_paragraph_destroy(q);
    q = fdk_paragraph_create("\xE3\x81\x8D\xE3\x82\x83" "\xE3\x81\x8D\xE3\x82\x83", -1);
    fdk_paragraph_set_font(q, sans);
    fdk_paragraph_set_width(q, 10 * 64);
    fdk_paragraph_set_line_break_flags(q, FDK_LINE_BREAK_CHINESE);
    CHECK(fdk_paragraph_line_count(q) == 4, "small kana break with the Chinese rule: %d lines",
          fdk_paragraph_line_count(q));
    fdk_paragraph_set_line_break_flags(q, 0);
    CHECK(fdk_paragraph_line_count(q) == 4, "and cut the same way without it: %d lines",
          fdk_paragraph_line_count(q));
    fdk_paragraph_set_line_break_flags(q, 7); /* only the known bit stays */
    CHECK(fdk_paragraph_line_count(q) == 4, "unknown flag bits are dropped");
    fdk_paragraph_destroy(q);
    /* a word wider than the line is cut where it stops fitting */
    q = fdk_paragraph_create("ab-cd", -1);
    fdk_paragraph_set_font(q, sans);
    fdk_paragraph_set_width(q, fdk_text_width_266(sans, "ab", 2) + 64);
    CHECK(fdk_paragraph_line_count(q) >= 2 && fdk_paragraph_line(q, 0, &li) && li.end == 2,
          "an unbreakable word is cut: %d lines, %d", fdk_paragraph_line_count(q), li.end);
    fdk_paragraph_destroy(q);
    fdk_paragraph_destroy(p);
}

/* ---- the line gap ------------------------------------------------------ */

/* A line is as tall as the fonts' own line height: ascent, descent and
 * the hhea line gap (fdk_font_line_height_266), the gap split half
 * above and half below the ink; a vertical column is as wide. The
 * generated test font has a gap of a fifth of its em, so this holds on
 * every machine whatever its system fonts say (WenQuanYi Zen Hei and
 * Sarasa Mono SC are installed fonts with a gap; DejaVu Sans has none).
 * A second font on the line never shortens the line below its own ink
 * box, and a line height of the paragraph's own keeps the split. */
static void test_line_gap(void)
{
    fdk_font *gap = fdk_font_load_px(FDK_FIXTURE_FONT, 0, 100);
    CHECK(gap != NULL, "the generated font with a line gap loads: %s", fdk_last_error());
    if (!gap)
        return;
    fdk_font_set_system_fallback(gap, false);
    int asc = fdk_font_ascent_266(gap), desc = fdk_font_descent_266(gap);
    int lh = fdk_font_line_height_266(gap);
    CHECK(asc == 80 * 64 && desc == 20 * 64 && lh == 120 * 64,
          "ascent 80, descent 20 and line height 120 px at 100 px: %d %d %d", asc / 64,
          desc / 64, lh / 64);
    fdk_paragraph *p = fdk_paragraph_create("A B", -1);
    fdk_paragraph_set_font(p, gap);
    fdk_line_info li;
    CHECK(fdk_paragraph_line_count(p) == 1 && fdk_paragraph_line(p, 0, &li) &&
              li.height == lh && fdk_paragraph_height_266(p) == lh,
          "the line is the font's line height tall: %d", li.height / 64);
    CHECK(li.ascent == asc + (lh - asc - desc) / 2 && li.baseline == li.ascent,
          "half the gap above the ink: ascent %d", li.ascent / 64);
    /* two lines: the second one line height lower */
    fdk_paragraph *q = fdk_paragraph_create("A\nB", -1);
    fdk_paragraph_set_font(q, gap);
    fdk_line_info l0, l1;
    CHECK(fdk_paragraph_line_count(q) == 2 && fdk_paragraph_line(q, 0, &l0) &&
              fdk_paragraph_line(q, 1, &l1) && l0.height == lh && l1.y == lh &&
              l1.baseline - l0.baseline == lh && fdk_paragraph_height_266(q) == 2 * lh,
          "every line of the font is its line height tall");
    fdk_paragraph_destroy(q);
    /* an empty paragraph is as tall as a line of its font */
    q = fdk_paragraph_create("", 0);
    fdk_paragraph_set_font(q, gap);
    fdk_line_info le;
    CHECK(fdk_paragraph_line(q, 0, &le) && le.height == lh && le.ascent == li.ascent,
          "an empty line of the font has the same box");
    fdk_paragraph_destroy(q);
    /* the column of vertical writing is as wide */
    fdk_paragraph_set_vertical(p, true);
    fdk_line_info lv;
    CHECK(fdk_paragraph_line(p, 0, &lv) && lv.width == lh && lv.height > 0 &&
              fdk_paragraph_width_266(p) == lh,
          "the column is the font's line height wide: %d", lv.width / 64);
    fdk_rect_266 c;
    CHECK(fdk_paragraph_caret_rect(p, 0, FDK_AFFINITY_AFTER, &c) && c.x == 0 && c.w == lh,
          "a caret spans the column");
    fdk_paragraph_destroy(p);
    /* the line height of the paragraph's own: the leading is split too */
    p = fdk_paragraph_create("A", -1);
    fdk_paragraph_set_font(p, gap);
    fdk_paragraph_set_line_height(p, 160 * 64);
    CHECK(fdk_paragraph_line(p, 0, &li) && li.height == 160 * 64 &&
              li.ascent == asc + (160 * 64 - asc - desc) / 2,
          "a fixed line height splits its leading: %d", li.ascent / 64);
    fdk_paragraph_destroy(p);
    /* a taller font next to the gap font: the line keeps the taller ink
     * box when that is taller than either line height, and the ascent
     * measured to the baseline follows from both */
    int sa = fdk_font_ascent_266(sans), sd = fdk_font_descent_266(sans);
    int slh = fdk_font_line_height_266(sans);
    fdk_font *big = fdk_font_load_px(SANS, 0, 100);
    if (big) {
        fdk_font_set_system_fallback(big, false);
        sa = fdk_font_ascent_266(big);
        sd = fdk_font_descent_266(big);
        slh = fdk_font_line_height_266(big);
    }
    fdk_font *tall = big ? big : sans;
    CHECK(sa + sd > asc + desc, "the second font's ink box is taller: %d", (sa + sd) / 64);
    p = fdk_paragraph_create("AB", -1);
    fdk_paragraph_set_font(p, gap);
    fdk_run_style st = { 1, 2, tall, 0, 0, false, false, 0 };
    CHECK(fdk_paragraph_add_style(p, &st) == 0, "the second font over the second letter");
    int ma = asc > sa ? asc : sa, md = desc > sd ? desc : sd;
    int mh = lh > slh ? lh : slh;
    int want = ma + md > mh ? ma + md : mh;
    CHECK(fdk_paragraph_line(p, 0, &li) && li.height == want &&
              li.ascent == ma + (want - ma - md) / 2,
          "the taller ink box wins when it is taller: height %d (want %d)", li.height / 64,
          want / 64);
    fdk_paragraph_destroy(p);
    fdk_font_destroy(big);
    fdk_font_destroy(gap);
}

/* ---- vertical writing -------------------------------------------------- */

static void test_vertical(fdk_font *cjk)
{
    const char *t = cjk ? "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E Latin \xE3\x81\xA7\xE3\x81\x99\xE3\x80\x82\xE4\xB8\xAD"
                        : "abc def ghi";
    fdk_paragraph *p = fdk_paragraph_create(t, -1);
    fdk_paragraph_set_font(p, cjk ? cjk : sans);
    fdk_paragraph_set_vertical(p, true);
    fdk_paragraph_set_width(p, 100 * 64);
    int n = fdk_paragraph_line_count(p);
    CHECK(n >= 2, "columns, got %d", n);
    fdk_line_info li, lj;
    bool ok = true;
    fdk_paragraph_line(p, 0, &lj);
    for (int i = 0; i < n; i++) {
        if (!fdk_paragraph_line(p, i, &li) || li.y != 0 || li.width <= 0 || li.width != lj.width)
            ok = false;
    }
    CHECK(ok, "every column starts at the top and is as wide");
    CHECK(fdk_paragraph_line(p, 0, &li) && fdk_paragraph_line(p, 1, &lj) && li.x > lj.x,
          "the first line is the rightmost column");
    CHECK(fdk_paragraph_line(p, 0, &li) && fdk_paragraph_line(p, n - 1, &lj) && lj.x == 0 &&
          li.x + li.width == fdk_paragraph_width_266(p),
          "the columns fill the width");
    CHECK(fdk_paragraph_height_266(p) >= li.height && li.height > 0, "the height is the longest column");
    CHECK(li.width > fdk_font_line_height_266(cjk ? cjk : sans) - 64, "a column is a line height wide");
    /* a caret is a horizontal line along the column */
    fdk_rect_266 c;
    CHECK(fdk_paragraph_caret_rect(p, 0, FDK_AFFINITY_AFTER, &c) && c.x == li.x && c.y == 0 &&
          c.w == li.width && c.h == 64,
          "the first caret");
    CHECK(fdk_paragraph_caret_rect(p, 3, FDK_AFFINITY_AFTER, &c) && c.x == li.x && c.y > 0 &&
          c.w == li.width,
          "a caret down the column");
    /* hit tests run down the column */
    fdk_caret_affinity af;
    CHECK(fdk_paragraph_hit_test(p, li.x + li.width / 2, c.y, &af) == 3, "the hit at a caret");
    CHECK(fdk_paragraph_hit_test(p, li.x + li.width / 2, li.height + 64, &af) == li.end,
          "the hit past the column's end is its end: %d",
          fdk_paragraph_hit_test(p, li.x + li.width / 2, li.height + 64, &af));
    CHECK(fdk_paragraph_hit_test(p, -64, 0, &af) == (int)strlen(t) && af == FDK_AFFINITY_AFTER,
          "left of every column is the end");
    CHECK(fdk_paragraph_hit_test(p, fdk_paragraph_width_266(p) + 64, 0, &af) == 0 &&
              af == FDK_AFFINITY_BEFORE,
          "right of every column is the start");
    /* moving down goes to the next column (to the left) */
    int b = fdk_paragraph_move_caret(p, 1, FDK_AFFINITY_AFTER, FDK_MOVE_DOWN, &af);
    CHECK(b == lj.start || (b > 0 && b < (int)strlen(t)), "down from a column lands in the next: %d", b);
    /* the selection box of a range in the column */
    fdk_rect_266 r[4];
    int cnt = fdk_paragraph_selection_rects(p, 0, 3, r, 4);
    CHECK(cnt == 1 && r[0].x == li.x && r[0].w == li.width && r[0].y == 0 && r[0].h == c.y,
          "a selection box in a column");
    /* ink: drawn in the rightmost column, nothing left of the columns */
    fdk_canvas *cv = fdk_canvas_create(200, 160);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    int top, bottom, left, right;
    int cx0 = 10 + li.x / 64, cx1 = 10 + (li.x + li.width + 63) / 64;
    CHECK(ink_bounds(cv, cx0, 0, cx1 - cx0, 160, &top, &bottom, &left, &right),
          "ink in the first column");
    CHECK(colour_in(cv, cx0 - 2, 0, 2, 160, INK_BLACK) == 0, "no ink just left of the first column");
    CHECK(ink_bounds(cv, 0, 0, 200, 160, &top, &bottom, &left, &right), "ink in columns");
    CHECK(top >= 10 && bottom < 10 + fdk_paragraph_height_266(p) / 64 + 1,
          "the ink runs down from the top: %d..%d", top, bottom);
    CHECK(colour_in(cv, 10 + fdk_paragraph_width_266(p) / 64 + 1, 0, 80, 160, INK_BLACK) == 0,
          "no ink left of the columns");
    CHECK(colour_in(cv, 0, 0, 10, 160, INK_BLACK) == 0, "no ink right of the columns");
    if (cjk) {
        /* upright ideographs fill the column's width more than rotated
         * Latin letters (which are as tall as the x-height) */
        fdk_paragraph *q = fdk_paragraph_create("\xE4\xB8\xAD\xE6\x96\x87", -1);
        fdk_paragraph_set_font(q, cjk);
        fdk_paragraph_set_vertical(q, true);
        fdk_canvas *c2 = fdk_canvas_create(60, 60);
        fdk_canvas_clear(c2, WHITE);
        fdk_canvas_draw_paragraph(c2, q, 10 * 64, 10 * 64);
        int t2, b2, l2, r2;
        CHECK(ink_bounds(c2, 0, 0, 60, 60, &t2, &b2, &l2, &r2), "upright ink");
        int wide = r2 - l2, tall = b2 - t2;
        CHECK(wide >= 10 && tall >= wide, "ideographs stand upright (wide %d, tall %d)", wide,
              tall);
        fdk_canvas_destroy(c2);
        fdk_paragraph_destroy(q);
    }
    fdk_canvas_destroy(cv);
    fdk_paragraph_destroy(p);
}

/* The generated font with vmtx, VORG and VVAR (tests/gen_vvar_font.py)
 * in vertical writing: an upright glyph takes its vertical advance down
 * the column (the glyphs 1 to 4: 1000, 1100, 1100 and 1100 units at
 * 20 px, the first long metric being .notdef's) and its vertical origin
 * sits on the column's center line at its place; HarfBuzz, shaped top
 * to bottom, gives the same advances. */
static void test_vertical_metrics(void)
{
    size_t size = 0;
    uint8_t *data = hbref_read(FDK_VVAR_FIXTURE, &size);
    CHECK(data != NULL, "the vertical fixture " FDK_VVAR_FIXTURE " reads");
    if (!data)
        return;
    fdk_font *f = fdk_font_load_mem(data, size, 0, 20);
    CHECK(f != NULL, "the vertical fixture loads");
    if (!f) {
        free(data);
        return;
    }
    const char *t = "\xE4\xB8\x80\xE4\xB8\x81\xE4\xB8\x82\xE4\xB8\x83"; /* U+4E00..U+4E03 */
    fdk_paragraph *p = fdk_paragraph_create(t, -1);
    fdk_paragraph_set_font(p, f);
    fdk_paragraph_set_vertical(p, true);
    static const int carets[] = { 0, 1280, 2688, 4096, 5504 };
    for (int i = 0; i <= 4; i++) {
        fdk_rect_266 c = { 0, 0, 0, 0 };
        CHECK(fdk_paragraph_caret_rect(p, 3 * i, FDK_AFFINITY_AFTER, &c) && c.y == carets[i] &&
                  c.h == 64 && c.w == 1280,
              "the caret after %d characters at y %d (height %d, width %d), expected y %d in a "
              "column of 1280", i, c.y, c.h, c.w, carets[i]);
    }
    CHECK(fdk_paragraph_height_266(p) == 5504, "the column's height %d, expected 5504",
          fdk_paragraph_height_266(p));
    CHECK(fdk_paragraph_width_266(p) == 1280, "the paragraph is one column of 1280 wide: %d",
          fdk_paragraph_width_266(p));
    if (hbref_available()) {
        fdk_shaped_glyph h[8];
        int m = hbref_shape_vertical(data, size, 0, 20, t, NULL, 0, h, 8);
        CHECK(m == 4, "HarfBuzz shapes %d glyphs top to bottom, expected 4", m);
        for (int i = 0; i < m && i < 4; i++)
            CHECK(h[i].gid == (uint32_t)(i + 1) && -h[i].x_advance == carets[i + 1] - carets[i],
                  "HarfBuzz glyph %d: %u, advance %d, place (%d, %d); expected glyph %u, advance "
                  "-%d", i, h[i].gid, h[i].x_advance, h[i].x_offset, h[i].y_offset, i + 1,
                  carets[i + 1] - carets[i]);
    }
    /* the ink: every glyph's vertical origin is VORG's default, 880
     * units up (the first glyph, a box x 0..500 and y 0..700, advances
     * 600: its ink starts 700 units below the origin; the last, x 0..800
     * and y 0..1000 with advance 900, sits 4096 down the column and
     * reaches its origin's height) */
    fdk_canvas *cv = fdk_canvas_create(100, 110);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    int top, bottom, left, right;
    CHECK(ink_bounds(cv, 0, 0, 100, 110, &top, &bottom, &left, &right), "ink in the column");
    CHECK(abs(left - 11) <= 1 && abs(right - 27) <= 1, "the ink's x from %d to %d, expected 11 to 27",
          left, right);
    CHECK(abs(top - 14) <= 1 && abs(bottom - 92) <= 1, "the ink's y from %d to %d, expected 14 to 92",
          top, bottom);
    CHECK(colour_in(cv, 0, 0, 100, 8, INK_BLACK) == 0 && colour_in(cv, 0, 100, 100, 10, INK_BLACK) == 0,
          "no ink above the column's top or below its end");
    fdk_canvas_destroy(cv);
    fdk_paragraph_destroy(p);
    fdk_font_destroy(f);
    free(data);
}

/* ---- attributes -------------------------------------------------------- */

static void test_styles(void)
{
    const char *t = "abc quick xyz";
    fdk_paragraph *p = fdk_paragraph_create(t, -1);
    fdk_paragraph_set_font(p, sans);
    fdk_run_style st = { 4, 9, bold, RED, 0, false, false, 0 };
    CHECK(fdk_paragraph_add_style(p, &st) == 0, "a bold red style over 'quick'");
    int plain = fdk_text_width_266(sans, t, -1);
    int mixed = fdk_text_width_266(bold, "quick", 5) - fdk_text_width_266(sans, "quick", 5);
    CHECK(fdk_paragraph_width_266(p) == plain + mixed, "the bold run is wider: %d vs %d",
          fdk_paragraph_width_266(p), plain + mixed);
    CHECK(caret_x(p, 4, FDK_AFFINITY_AFTER) == fdk_text_width_266(sans, "abc ", 4),
          "the caret before the run");
    CHECK(caret_x(p, 9, FDK_AFFINITY_AFTER) ==
              fdk_text_width_266(sans, "abc ", 4) + fdk_text_width_266(bold, "quick", 5),
          "the caret after the run");
    fdk_line_info li;
    fdk_paragraph_line(p, 0, &li);
    fdk_canvas *cv = fdk_canvas_create(240, 60);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    int x0 = 10 + caret_x(p, 4, FDK_AFFINITY_AFTER) / 64, x1 = 10 + caret_x(p, 9, FDK_AFFINITY_AFTER) / 64;
    int y0 = 10 + li.y / 64, y1 = y0 + li.height / 64;
    CHECK(colour_in(cv, x0, y0, x1 - x0, y1 - y0, INK_RED) > 20, "red ink in the run");
    /* a glyph's ink may reach a pixel past its advance */
    CHECK(colour_in(cv, 0, 0, x0 - 2, 60, INK_RED) == 0 &&
              colour_in(cv, x1 + 2, 0, 240 - x1 - 2, 60, INK_RED) == 0,
          "red ink only in the run");
    CHECK(colour_in(cv, 0, y0, x0, y1 - y0, INK_BLACK) > 0 && colour_in(cv, x1, y0, 240 - x1, y1 - y0, INK_BLACK) > 0,
          "black ink around the run");
    /* a style's font NULL means the paragraph's font */
    fdk_run_style st2 = { 0, 3, NULL, BLUE, 0, false, false, 0 };
    CHECK(fdk_paragraph_add_style(p, &st2) == 1, "a blue style over 'abc'");
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    int xb = 10 + fdk_text_width_266(sans, "abc", 3) / 64;
    CHECK(colour_in(cv, 0, y0, xb, y1 - y0, INK_BLUE) > 0, "blue ink over abc");
    CHECK(colour_in(cv, xb + 2, y0, x1 - xb - 2, y1 - y0, INK_BLUE) == 0, "blue ink only over abc");
    CHECK(colour_in(cv, x0, y0, x1 - x0, y1 - y0, INK_RED) > 20, "the red run is still red");
    fdk_paragraph_clear_styles(p);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    CHECK(colour_in(cv, 0, 0, 240, 60, INK_RED) == 0 && colour_in(cv, 0, 0, 240, 60, INK_BLUE) == 0 &&
          colour_in(cv, 0, 0, 240, 60, INK_BLACK) > 0,
          "cleared styles: plain black text");
    /* the latest style covering a byte wins */
    fdk_run_style st3 = { 4, 9, NULL, GREEN, 0, false, false, 0 };
    fdk_paragraph_add_style(p, &st);
    fdk_paragraph_add_style(p, &st3);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    CHECK(colour_in(cv, x0, y0, x1 - x0, y1 - y0, INK_GREEN) > 0, "the later style wins");
    CHECK(colour_in(cv, 0, 0, 240, 60, INK_RED) == 0, "the earlier one is gone");
    fdk_paragraph_clear_styles(p);
    fdk_canvas_destroy(cv);
    /* background, underline, strike */
    fdk_font_metrics m;
    fdk_font_get_metrics(sans, &m);
    fdk_run_style bg = { 4, 9, NULL, BLACK, 0xFFFFFF00u, false, false, 0 };
    fdk_paragraph_add_style(p, &bg);
    cv = fdk_canvas_create(240, 60);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    int bg_n = colour_in(cv, x0, y0, x1 - x0, y1 - y0, INK_YELLOW);
    CHECK(bg_n > (x1 - x0) * (y1 - y0) / 2, "the background fills the run: %d of %d", bg_n,
          (x1 - x0) * (y1 - y0));
    CHECK(colour_in(cv, 0, 0, x0, 60, INK_YELLOW) == 0, "no background outside the run");
    fdk_paragraph_clear_styles(p);
    fdk_run_style ul = { 4, 9, NULL, BLACK, 0, true, false, 0 };
    fdk_paragraph_add_style(p, &ul);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    /* the run in the paragraph's font now */
    x0 = 10 + caret_x(p, 4, FDK_AFFINITY_AFTER) / 64;
    x1 = 10 + caret_x(p, 9, FDK_AFFINITY_AFTER) / 64;
    int baseline = 10 + li.baseline / 64;
    bool found = false;
    for (int y = baseline; y < y1 + 1 && !found; y++)
        if (row_coverage(cv, y, x0, x1 - x0, INK_BLACK) > 0.9)
            found = true;
    CHECK(found, "an underline under the run");
    for (int y = 0; y < baseline - 2 && found; y++)
        CHECK(row_coverage(cv, y, x0, x1 - x0, INK_BLACK) < 0.9, "no line above the baseline");
    fdk_paragraph_clear_styles(p);
    fdk_run_style sk = { 4, 9, NULL, BLACK, 0, false, true, 0 };
    fdk_paragraph_add_style(p, &sk);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    found = false;
    for (int y = 0; y < baseline && !found; y++)
        if (row_coverage(cv, y, x0, x1 - x0, INK_BLACK) > 0.9)
            found = true;
    CHECK(found, "a strikeout through the run");
    fdk_paragraph_clear_styles(p);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, p, 10 * 64, 10 * 64);
    for (int y = 0; y < 60; y++)
        CHECK(row_coverage(cv, y, x0, x1 - x0, INK_BLACK) < 0.9, "no line without a decoration");
    /* rise: the run's ink moves up */
    fdk_paragraph *q = fdk_paragraph_create("bbb", -1);
    fdk_paragraph_set_font(q, sans);
    fdk_run_style rise = { 0, 3, NULL, BLACK, 0, false, false, 6 * 64 };
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, q, 10 * 64, 10 * 64);
    int t1, b1, l1, r1;
    CHECK(ink_bounds(cv, 0, 0, 240, 60, &t1, &b1, &l1, &r1), "plain ink");
    fdk_paragraph_add_style(q, &rise);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_paragraph(cv, q, 10 * 64, 10 * 64);
    int t2, b2, l2, r2;
    CHECK(ink_bounds(cv, 0, 0, 240, 60, &t2, &b2, &l2, &r2), "raised ink");
    CHECK(t2 <= t1 - 5 && b2 <= b1 - 5, "the rise lifts the ink: %d..%d to %d..%d", t1, b1,
          t2, b2);
    fdk_paragraph_destroy(q);
    fdk_canvas_destroy(cv);
    fdk_paragraph_destroy(p);
}

/* ---- font metrics ------------------------------------------------------ */

static void test_metrics(void)
{
    fdk_font_metrics m;
    memset(&m, 0xAA, sizeof m);
    fdk_font_get_metrics(NULL, &m);
    fdk_font_get_metrics(sans, NULL);
    fdk_font_get_metrics(sans, &m);
    CHECK(m.ascent > 0 && m.descent > 0, "ascent and descent");
    CHECK(m.ascent == fdk_font_ascent_266(sans) && m.descent == fdk_font_descent_266(sans),
          "the same as the font's");
    CHECK(m.line_gap >= 0, "the line gap");
    CHECK(m.x_height >= 0 && (m.x_height == 0 || m.cap_height > m.x_height),
          "x and cap heights (0 when the font does not say)");
    CHECK(m.underline_position > 0 && m.underline_thickness > 0, "the underline");
    CHECK(m.strikeout_position < 0 && m.strikeout_thickness > 0, "the strikeout");
    fdk_font_metrics b;
    fdk_font_get_metrics(bold, &b);
    CHECK(b.ascent == m.ascent && b.cap_height == m.cap_height, "the bold face's heights");
}

int main(void)
{
    /* FDK_TEST_SHAPER=1 runs the same layout through the built-in
     * shaper (the one used where libharfbuzz is not installed) */
    if (getenv("FDK_TEST_SHAPER"))
        fdk_set_shaper((fdk_shaper)atoi(getenv("FDK_TEST_SHAPER")));
    sans = fdk_font_load_px(SANS, 0, 20);
    bold = fdk_font_load_px(SANS_BOLD, 0, 20);
    if (!sans || !bold) {
        printf("paragraph_regression: FAIL DejaVu Sans is not installed\n");
        return 1;
    }
    fdk_font_set_system_fallback(sans, false);
    /* grayscale antialiasing: LCD fringes of black text are coloured */
    fdk_subpixel subpixel = fdk_text_subpixel();
    fdk_text_set_subpixel(FDK_SUBPIXEL_NONE);
    test_bad_arguments();
    test_lines();
    test_alignment();
    test_justification();
    test_bidi();
    test_hit_test();
    test_selection();
    test_movement();
    test_tabs();
    test_elision();
    test_breaks();
    test_styles();
    test_metrics();
    test_line_gap();
    /* a CJK font for vertical writing. FDK_TEST_CJK_FONT names one (a
     * path, or a path and a face index after a comma: a .ttc's); it must
     * load and cover the ideographs, or the run fails. Otherwise every
     * system font is looked through (the enumeration's own count: a
     * fixed cap hides the CJK families that sort late). */
    fdk_font *cjk = NULL;
    const char *forced = getenv("FDK_TEST_CJK_FONT");
    if (forced && *forced) {
        char path[512];
        int face = 0;
        snprintf(path, sizeof path, "%s", forced);
        char *comma = strrchr(path, ',');
        if (comma && comma[1] && strspn(comma + 1, "0123456789") == strlen(comma + 1)) {
            face = atoi(comma + 1);
            *comma = '\0';
        }
        cjk = fdk_font_load_px(path, face, 16);
        if (cjk) {
            fdk_font_set_system_fallback(cjk, false);
            if (!fdk_font_covers(cjk, 0x4E2D) || !fdk_font_covers(cjk, 'L'))
                cjk = (fdk_font_destroy(cjk), (fdk_font *)NULL);
        }
        CHECK(cjk != NULL, "the CJK font %s loads and covers U+4E2D and Latin (%s)", forced,
              fdk_last_error());
    } else {
        int total = fdk_font_enumerate(NULL, 0);
        fdk_font_info *infos = total > 0 ? malloc((size_t)total * sizeof *infos) : NULL;
        int n = infos ? fdk_font_enumerate(infos, total) : 0;
        for (int i = 0; i < n && !cjk; i++) {
            fdk_font *f = fdk_font_load_px(infos[i].path, 0, 16);
            if (!f)
                continue;
            fdk_font_set_system_fallback(f, false);
            if (fdk_font_covers(f, 0x4E2D) && fdk_font_covers(f, 'L'))
                cjk = f;
            else
                fdk_font_destroy(f);
        }
        free(infos);
        if (!cjk)
            SKIP("no CJK font installed: vertical writing checked with Latin only");
    }
    test_vertical(cjk);
    test_vertical_metrics();
    fdk_font_destroy(cjk);
    fdk_font_destroy(sans);
    fdk_font_destroy(bold);
    fdk_text_set_subpixel(subpixel);
    printf("paragraph_regression: %d failures, %d skips\n", fails, skips);
    return fails ? 1 : 0;
}

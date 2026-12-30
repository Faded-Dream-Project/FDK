/*
 * textseg_regression — Unicode text segmentation: grapheme clusters,
 * word boundaries, line breaks and script runs over UTF-8. The cases
 * are a selection from the Unicode 16.0 conformance files (every rule
 * family at least once; the files themselves are run by
 * tests/clients/textseg_conformance.c when they are at hand) and the
 * API contract: the ends of the string, positions inside a character,
 * invalid bytes, the steps, the Chinese tailoring and bad arguments.
 */
#include <fdk/fdk.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("textseg_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

/* the boundaries of a string as a compact "a|b-c" picture */
static void picture(const char *utf8, int len, int flags, char *out, size_t cap,
                    bool (*fn)(const char *, int, int, int))
{
    size_t o = 0;
    int at = 0;
    while (at < len && o + 8 < cap) {
        out[o++] = fn(utf8, len, at, flags) && at > 0 ? '|' : '-';
        int n = 1;
        while (at + n < len && (((unsigned char)utf8[at + n] & 0xC0) == 0x80))
            n++;
        at += n;
    }
    out[o] = 0;
}

static bool g(const char *s, int len, int at, int flags)
{
    (void)flags;
    return fdk_utf8_grapheme_boundary(s, len, at);
}
static bool w(const char *s, int len, int at, int flags)
{
    (void)flags;
    return fdk_utf8_word_boundary(s, len, at);
}
static bool l(const char *s, int len, int at, int flags)
{
    return fdk_utf8_line_break_boundary(s, len, at, flags);
}

/* One case: the UTF-8 text and the expected boundaries as a string of
 * one character per cluster/word/break decision: '|' a boundary before
 * the character, '-' none. */
static void case_g(const char *utf8, const char *expect)
{
    char got[256];
    picture(utf8, (int)strlen(utf8), 0, got, sizeof got, g);
    CHECK(!strcmp(got, expect), "graphemes of \"%s\" (%d bytes): got %s, expected %s",
          utf8, (int)strlen(utf8), got, expect);
}

static void case_w(const char *utf8, const char *expect)
{
    char got[256];
    picture(utf8, (int)strlen(utf8), 0, got, sizeof got, w);
    CHECK(!strcmp(got, expect), "words of \"%s\" (%d bytes): got %s, expected %s",
          utf8, (int)strlen(utf8), got, expect);
}

static void case_lf(const char *utf8, const char *expect, int flags)
{
    char got[256];
    picture(utf8, (int)strlen(utf8), flags, got, sizeof got, l);
    CHECK(!strcmp(got, expect), "line breaks of \"%s\" (%d bytes, flags %d): got %s, expected %s",
          utf8, (int)strlen(utf8), flags, got, expect);
}

static uint32_t script4(const char *code)
{
    return FDK_SCRIPT(code[0], code[1], code[2], code[3]);
}

#define case_l(utf8, expect) case_lf(utf8, expect, 0)

int main(void)
{
    /* ---- grapheme clusters: base and marks, Hangul, emoji, flags ---- */
    case_g("a\xCC\x88", "--");                 /* a + combining diaeresis */
    case_g("a\xCC\x88\xCC\x81", "---");        /* two marks */
    case_g("\r\n", "--");                      /* CRLF is one */
    case_g("a\r\nb", "-|-|");
    case_g("a\r", "-|");
    case_g("a\nb", "-||");
    case_g("\xE1\x84\x80\xE1\x85\xA1\xE1\x86\xA8", "---"); /* L V T */
    case_g("\xE1\x84\x80\xE1\x85\xA1", "--");   /* L V */
    case_g("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x8F\xBB", "---"); /* man ZWJ skin tone */
    case_g("\xF0\x9F\x91\xA8\xF0\x9F\x8F\xBB", "--");       /* emoji modifier */
    case_g("\xF0\x9F\x87\xA6\xF0\x9F\x87\xB7", "--");       /* a flag */
    case_g("\xF0\x9F\x87\xA6\xF0\x9F\x87\xB7\xF0\x9F\x87\xA6", "--|"); /* two and a half */
    case_g("\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xA4", "---"); /* क्क: GB9c */
    case_g("a\xE2\x99\xA8\xE2\x80\x8D\xF0\x9F\x98\x80", "-|--"); /* Extend ZWJ after text, then emoji: GB11 needs ExtPict */
    case_g("\xF0\x9F\x98\x80\xE2\x99\xA8\xE2\x80\x8D\xF0\x9F\x98\x81", "-|--"); /* ExtPict Extend ZWJ ExtPict */
    CHECK(fdk_utf8_grapheme_boundary("ab", 2, 0) && fdk_utf8_grapheme_boundary("ab", 2, 2),
          "the ends are boundaries");
    CHECK(!fdk_utf8_grapheme_boundary("a\xCC\x88", 3, 2), "no boundary inside a character");
    CHECK(!fdk_utf8_grapheme_boundary("ab", -1, 1) && !fdk_utf8_grapheme_boundary(NULL, 1, 0) &&
              !fdk_utf8_grapheme_boundary("ab", 2, 3) && !fdk_utf8_grapheme_boundary("ab", 2, -1),
          "bad arguments: no boundary");
    case_g("a\xFF""b", "-||");                  /* an invalid byte is its own */
    CHECK(fdk_utf8_next_grapheme("a\xCC\x88""b", 4, 0) == 3, "the next cluster after the start skips the mark");
    CHECK(fdk_utf8_next_grapheme("a\xCC\x88""b", 4, 3) == 4, "the next cluster after b is the end");
    CHECK(fdk_utf8_next_grapheme("a\xCC\x88""b", 4, 4) == -1, "no cluster after the end");
    CHECK(fdk_utf8_next_grapheme("a\xCC\x88""b", 4, 2) == -1, "a position inside a character: none");
    CHECK(fdk_utf8_prev_grapheme("a\xCC\x88""b", 4, 4) == 3 && fdk_utf8_prev_grapheme("a\xCC\x88""b", 4, 3) == 0,
          "the previous cluster");
    CHECK(fdk_utf8_prev_grapheme("a", 1, 0) == -1 && fdk_utf8_prev_grapheme("a", 1, 2) == -1,
          "no cluster before the start");

    /* ---- word boundaries ---- */
    case_w("hello world", "-----||----");
    case_w("e.g. it's", "---|||---");           /* letters across '.' and '\'' */
    case_w("3,456.789 x", "---------||");
    case_w("can't", "-----");
    case_w("foo_bar", "-------");
    case_w("a b", "-||");
    case_w("a  b", "-|-|");                     /* spaces stay together (WB3d) */
    case_w("\xE3\x82\xAB\xE3\x82\xBF\xE3\x82\xAB\xE3\x83\x8A", "----"); /* カタカナ */
    case_w("\xF0\x9F\x87\xA6\xF0\x9F\x87\xB7 x", "--||");             /* a flag is a word */
    case_w("a\r\nb", "-|-|");
    case_w("\xD7\x90\"x", "-||");             /* Hebrew letter, double quote */
    case_w("1a", "--");
    case_w("a1", "--");
    case_w("1.5", "---");
    case_w("1 . 5", "-||||");                  /* spaces around the dot */
    CHECK(fdk_utf8_word_boundary("ab", 2, 0) && fdk_utf8_word_boundary("ab", 2, 2),
          "the ends are word boundaries");
    CHECK(!fdk_utf8_word_boundary("a\xCC\x88", 3, 2), "no word boundary inside a character");
    CHECK(fdk_utf8_next_word("hello world", 11, 0) == 5 && fdk_utf8_next_word("hello world", 11, 5) == 6 &&
              fdk_utf8_next_word("hello world", 11, 6) == 11 &&
              fdk_utf8_next_word("hello world", 11, 11) == -1,
          "the next word");
    CHECK(fdk_utf8_prev_word("hello world", 11, 11) == 6 && fdk_utf8_prev_word("hello world", 11, 6) == 5 &&
              fdk_utf8_prev_word("hello world", 11, 5) == 0 &&
              fdk_utf8_prev_word("hello world", 11, 0) == -1,
          "the previous word");
    CHECK(fdk_utf8_next_word("a\xCC\x88""b", 4, 1) == 4 && fdk_utf8_next_word("a\xCC\x88""b", 4, 2) == -1,
          "from the mark of a cluster the next word is after it; a byte inside a character: none");

    /* ---- line breaks ---- */
    case_l("hello world", "------|----");          /* after the space */
    case_l("hello, world", "-------|----");       /* not before the comma */
    case_l("foo(bar)", "--------");            /* not inside the parentheses */
    case_l("1,000.50", "--------");
    case_l("well-known", "-----|----");         /* after the hyphen */
    case_l("a\xE2\x80\x94\xC2\xA0" "b", "-|--"); /* em dash + NBSP: one unbreakable run */
    case_l("\xE4\xB8\xAD\xE6\x96\x87", "-|");   /* 中文: between ideographs */
    case_l("a(\xE2\x80\x94) b", "-----|");     /* no break around an em dash in parentheses */
    case_l("a\xE2\x80\x94 b", "-|-|");        /* after the dash's space */
    case_l("a\xC2\xAB b", "---|");             /* « (Pi quote) keeps its space: LB 15a */
    case_l("( )", "---");                        /* LB 14: nothing inside empty parentheses */
    case_l("a\xE2\x80\x91""b", "---");           /* word joiner */
    case_l("a\xE2\x80\x8B" "b", "--|");       /* zero width space: break after it */
    case_l("a\xE2\x80\x8D\xF0\x9F\x98\x80", "---"); /* ZWJ before an emoji */
    case_l("\xF0\x9F\x87\xA6\xF0\x9F\x87\xB7 x", "---|"); /* flag, space, x */
    case_l("a\xCC\x88""b", "---");               /* a mark stays with its base */
    case_l("a\xCC\x88" " ", "---");           /* ... and a space breaks after itself */
    case_l("x 23", "--|-");                   /* no break inside a number */
    case_l("$23", "---");
    case_l("23%", "---");
    case_l("a\nb", "--|");                   /* mandatory breaks are breaks too */
    case_l("\xE3\x81\x82\xE3\x81\x81", "--");   /* あぁ: the small kana is a non-starter */
    case_lf("\xE3\x81\x82\xE3\x81\x81", "-|", FDK_LINE_BREAK_CHINESE); /* CJKV: break anywhere */
    case_l("a\xE3\x81\x82\xE3\x81\x81", "-|-");
    case_l("3 = 1 + 2", "--|-|-|-|");
    CHECK(fdk_utf8_line_break_boundary("ab", 2, 2, 0), "the end is a break");
    CHECK(!fdk_utf8_line_break_boundary("ab", 2, 0, 0), "the start is not a break");
    CHECK(!fdk_utf8_line_break_boundary("a\xCC\x88", 3, 2, 0), "no line break inside a character");
    CHECK(!fdk_utf8_line_break_boundary("ab", -1, 1, 0) && !fdk_utf8_line_break_boundary(NULL, 1, 0, 0),
          "bad arguments: no break");
    CHECK(fdk_utf8_next_line_break("hello world", 11, 0, 0) == 6 &&
              fdk_utf8_next_line_break("hello world", 11, 6, 0) == 11 &&
              fdk_utf8_next_line_break("hello world", 11, 11, 0) == -1,
          "the next line break");
    CHECK(fdk_utf8_prev_line_break("hello world", 11, 11, 0) == 6 &&
              fdk_utf8_prev_line_break("hello world", 11, 6, 0) == 0 &&
              fdk_utf8_prev_line_break("hello world", 11, 0, 0) == -1,
          "the previous line break");
    CHECK(fdk_utf8_next_line_break("hello world", 11, 3, 0) == 6, "from inside a word");

    /* ---- scripts ---- */
    CHECK(fdk_utf8_script("abc", 3, 1) == script4("Latn"), "Latin");
    CHECK(fdk_utf8_script("\xD0\xB0\xD0\xB1\xD0\xB2", 6, 2) == script4("Cyrl"), "Cyrillic");
    CHECK(fdk_utf8_script("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", 9, 3) == script4("Hani"), "Han");
    CHECK(fdk_utf8_script("\xD8\xB9\xD8\xB1\xD8\xA8\xD9\x8A", 8, 6) == script4("Arab"), "Arabic");
    CHECK(fdk_utf8_script("abc 123", 7, 4) == script4("Latn"), "digits after Latin text are Latin");
    CHECK(fdk_utf8_script("123 abc", 7, 1) == script4("Latn"), "digits before any script take the following one");
    CHECK(fdk_utf8_script("123", 3, 1) == script4("Zyyy"), "digits alone are Common");
    CHECK(fdk_utf8_script("a\xCC\x88", 3, 1) == script4("Latn"), "a combining mark takes its base's script");
    CHECK(fdk_utf8_script("ab", 2, 2) == 0 && fdk_utf8_script(NULL, 1, 0) == 0 &&
              fdk_utf8_script("a\xCC\x88", 3, 2) == 0 && fdk_utf8_script("ab", 2, -1) == 0,
          "a bad position: no script");
    CHECK(fdk_utf8_next_script_run("abc\xD0\xB0\xD0\xB1", 7, 0) == 3, "the run ends where the script changes");
    CHECK(fdk_utf8_next_script_run("abc\xD0\xB0\xD0\xB1", 7, 3) == 7, "the last run ends at the end");
    CHECK(fdk_utf8_next_script_run("abc 123", 7, 0) == 7, "Common characters stay in the run");
    CHECK(fdk_utf8_next_script_run("ab", 2, 1) == 2 && fdk_utf8_next_script_run("ab", 2, 2) == -1,
          "the run from the last character; a bad position");

    printf("textseg_regression: %s\n", fails ? "FAILED" : "all checks passed");
    return fails ? 1 : 0;
}

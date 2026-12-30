/*
 * textseg_conformance — the Unicode conformance tests of the text
 * segmentation (GraphemeBreakTest.txt, WordBreakTest.txt,
 * LineBreakTest.txt of the character database) against the public
 * boundary predicates. Every line of a test file is one string with
 * the expected break (÷) or no-break (×) between each pair of
 * characters; the client builds the UTF-8 string and asks FDK about
 * every boundary. Lines with unpaired surrogates cannot be UTF-8 and
 * are counted as skipped.
 *
 *   textseg_conformance <ucd directory>
 *
 * The directory holds auxiliary/GraphemeBreakTest.txt,
 * auxiliary/WordBreakTest.txt and auxiliary/LineBreakTest.txt.
 */
#include <fdk/fdk.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int utf8_put(char *out, uint32_t cp)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* one test line: the code points and the break between each pair */
typedef struct {
    uint32_t cp[64];
    int n;
    bool brk[65]; /* brk[i]: a break before cp[i] (i == n: the end) */
} line;

static bool parse_line(const char *text, line *l)
{
    l->n = 0;
    l->brk[0] = true;
    bool expect_op = true, last_break = true;
    const char *p = text;
    while (*p && *p != '#') {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p || *p == '#')
            break;
        if (expect_op) {
            if (p[0] == (char)0xC3 && p[1] == (char)0xB7) { /* ÷ */
                last_break = true;
            } else if (p[0] == (char)0xC3 && p[1] == (char)0x97) { /* × */
                last_break = false;
            } else {
                return false;
            }
            p += 2;
            if (l->n < 65)
                l->brk[l->n ? l->n : 0] = last_break;
            expect_op = false;
            continue;
        }
        char *end;
        unsigned long v = strtoul(p, &end, 16);
        if (end == p || l->n >= 64)
            return false;
        p = end;
        l->cp[l->n++] = (uint32_t)v;
        l->brk[l->n] = last_break;
        expect_op = true;
    }
    return l->n > 0;
}

static int run(const char *path, int which, int *skipped)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        printf("textseg_conformance: cannot open %s\n", path);
        return -1;
    }
    char buf[4096];
    int total = 0, fails = 0, shown = 0, lineno = 0;
    while (fgets(buf, sizeof buf, f)) {
        lineno++;
        if (buf[0] == '#' || buf[0] == '\n')
            continue;
        line l;
        if (!parse_line(buf, &l))
            continue;
        bool surrogate = false;
        for (int i = 0; i < l.n; i++)
            if (l.cp[i] >= 0xD800 && l.cp[i] <= 0xDFFF)
                surrogate = true;
        if (surrogate) {
            (*skipped)++;
            continue;
        }
        char utf8[256];
        int len = 0;
        int at[65];
        for (int i = 0; i < l.n; i++) {
            at[i] = len;
            len += utf8_put(utf8 + len, l.cp[i]);
        }
        at[l.n] = len;
        total++;
        for (int i = 0; i <= l.n; i++) {
            bool got;
            switch (which) {
            case 0:
                got = fdk_utf8_grapheme_boundary(utf8, len, at[i]);
                break;
            case 1:
                got = fdk_utf8_word_boundary(utf8, len, at[i]);
                break;
            default:
                got = fdk_utf8_line_break_boundary(utf8, len, at[i], 0);
                break;
            }
            if (got != l.brk[i]) {
                fails++;
                if (shown++ < (getenv("SEG_ALL") ? 100000 : 12)) {
                    printf("  %s line: ", path);
                    for (int k = 0; k < l.n; k++)
                        printf("%s%04X", k == i ? (l.brk[k] ? "|" : "!") : (l.brk[k] ? " " : "-"), l.cp[k]);
                    printf("%s  line %d at %d: expected %s, got %s\n", l.brk[l.n] ? " |" : " -",
                           lineno, i,
                           l.brk[i] ? "break" : "no break", got ? "break" : "no break");
                }
            }
        }
    }
    fclose(f);
    printf("textseg_conformance: %s: %d strings, %d wrong boundaries\n", path, total, fails);
    return fails;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: textseg_conformance <ucd directory>\n");
        return 2;
    }
    char path[512];
    int skipped = 0, fails = 0;
    static const char *const files[] = { "auxiliary/GraphemeBreakTest.txt",
                                         "auxiliary/WordBreakTest.txt",
                                         "auxiliary/LineBreakTest.txt" };
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "%s/%s", argv[1], files[i]);
        int r = run(path, i, &skipped);
        fails += r < 0 ? 1 : r;
    }
    printf("textseg_conformance: %d lines with surrogates skipped; %s\n", skipped,
           fails ? "FAILED" : "all boundaries as expected");
    return fails ? 1 : 0;
}

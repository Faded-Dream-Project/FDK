/*
 * bidi_levels_conformance — the resolved embedding levels of FDK's
 * bidi algorithm against the Unicode conformance file
 * BidiCharacterTest.txt (one paragraph per line: the code points, the
 * paragraph level — 2 stands for "detected" — and the expected level
 * of every character; the removed controls get an "x"). The 16.0
 * file resolves exactly (91,707 paragraphs); the isolate controls are
 * retyped by an override in force (X5a-X5c, X6a) and take N1/N2 and
 * I1/I2 like any other character, which is what the four "override
 * applied to isolates" paragraphs expect.
 *
 *   bidi_levels_conformance <ucd directory>
 */
#include <fdk/fdk.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool fdk__bidi_levels(const uint32_t *cps, int n, int base, uint8_t *levels);

int main(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: bidi_levels_conformance <ucd directory>\n");
        return 2;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/BidiCharacterTest.txt", argv[1]);
    FILE *f = fopen(path, "r");
    if (!f) {
        printf("bidi_levels_conformance: cannot open %s\n", path);
        return 2;
    }
    char buf[65536];
    int total = 0, fails = 0, shown = 0, lineno = 0;
    while (fgets(buf, sizeof buf, f)) {
        lineno++;
        if (buf[0] == '#' || buf[0] == '\n')
            continue;
        char *fields[5];
        int nf = 1;
        fields[0] = buf;
        for (char *s = buf; *s && nf < 5; s++)
            if (*s == ';') {
                *s = 0;
                fields[nf++] = s + 1;
            }
        if (nf < 5)
            continue;
        uint32_t cps[512];
        int n = 0;
        for (char *s = fields[0]; *s && n < 512;) {
            char *end;
            unsigned long v = strtoul(s, &end, 16);
            if (end == s)
                break;
            cps[n++] = (uint32_t)v;
            s = end;
        }
        int para = atoi(fields[1]);
        uint8_t expect[512], levels[512];
        int ne = 0;
        /* a level per character; "x" marks a character X9 removes (its
         * level is not tested) */
        for (char *s = fields[3]; *s && ne < 512;) {
            while (*s == ' ')
                s++;
            if (!*s || *s == '\n')
                break;
            if (*s == 'x') {
                expect[ne++] = 255;
                s++;
                continue;
            }
            char *end;
            unsigned long v = strtoul(s, &end, 16);
            if (end == s)
                break;
            expect[ne++] = (uint8_t)v;
            s = end;
        }
        if (ne != n) {
            printf("  line %d: %d levels for %d characters\n", lineno, ne, n);
            fails++;
            continue;
        }
        total++;
        if (!fdk__bidi_levels(cps, n, para == 2 ? -1 : para, levels)) {
            printf("  line %d: out of memory\n", lineno);
            fails++;
            continue;
        }
        for (int k = 0; k < n; k++)
            if (expect[k] != 255 && levels[k] != expect[k]) {
                fails++;
                if (shown++ < 12)
                    printf("  line %d character %d (U+%04X): level %d, expected %d\n", lineno, k,
                           cps[k], levels[k], expect[k]);
                break;
            }
    }
    fclose(f);
    printf("bidi_levels_conformance: %d paragraphs, %d wrong\n",
           total, fails);
    return fails ? 1 : 0;
}

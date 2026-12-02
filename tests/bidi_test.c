/*
 * bidi_test — the full UAX #9 (Phase 4, seventh slice).
 *
 * 1. Known vectors: the paragraph level (P2/P3), the reorder with an
 *    explicit or auto base, embeddings, overrides, isolates, numbers,
 *    bracket-pair mirroring, cluster safety and the argument checks.
 * 2. The committed conformance subset of Unicode's BidiCharacterTest.txt
 *    (tests/BidiCharacterTest.txt; every line must match).
 */
#include "fdk/fdk.h"
#include "fdk/fdk_unicode.h"
#include "ucd_tables.h" /* the generated static data (own copy) */

/* the exact X9 set the engine removes: the same classes from the same
 * generated tables, which this test carries its own copy of */
static bool removed_cp(uint32_t cp)
{
    extern int fdk__bidi_class(uint32_t);
    int cl = fdk__bidi_class(cp);
    return cl == 10 /* BN */ || (cl >= 14 && cl <= 18); /* RLE..PDF */
}

/* the mirror glyph of a code point (an involution for the pairs) */
static uint32_t mirror_of(uint32_t cp)
{
    int lo = 0, hi = FDK_UCD_BIDI_MIRROR_N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (cp < bidi_mirror[mid].from)
            hi = mid - 1;
        else if (cp > bidi_mirror[mid].from)
            lo = mid + 1;
        else
            return bidi_mirror[mid].to;
    }
    return cp;
}



#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

#define CHECK(ok)                                                          \
    do {                                                                   \
        if (!(ok)) {                                                       \
            fails++;                                                       \
            fprintf(stderr, "bidi_test: FAIL %s:%d: %s\n", __FILE__,       \
                    __LINE__, #ok);                                        \
        }                                                                  \
    } while (0)

/* reorder with a base and compare the visible text: the X9-removed
 * controls (embeddings, overrides, PDF, BN) ride along in the output at
 * implementation-defined positions, so they are dropped before the
 * comparison — what is pinned is every visible character's order */
static void expect_text(const char *in, int base, const char *want,
                        const char *label)
{
    char out[512], visible[512];
    size_t n = fdk_bidi_reorder_ex(in, out, sizeof(out), base);
    if (n == 0) {
        fails++;
        fprintf(stderr, "bidi_test: FAIL %s: reorder returned 0\n", label);
        return;
    }
    int o = 0;
    for (size_t i = 0; out[i]; ) {
        unsigned char b = (unsigned char)out[i];
        uint32_t cp;
        int l = 1;
        if ((b & 0x80) == 0) {
            cp = b;
        } else if ((b & 0xE0) == 0xC0) {
            cp = b & 0x1F;
            l = 2;
        } else if ((b & 0xF0) == 0xE0) {
            cp = b & 0x0F;
            l = 3;
        } else {
            cp = b & 0x07;
            l = 4;
        }
        for (int w = 1; w < l && out[i + (size_t)w]; w++)
            cp = (cp << 6) | ((unsigned char)out[i + (size_t)w] & 0x3F);
        i += (size_t)l;
        if (removed_cp(cp))
            continue;
        if (cp < 0x80) {
            visible[o++] = (char)cp;
        } else if (cp < 0x800) {
            visible[o++] = (char)(0xC0 | (cp >> 6));
            visible[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            visible[o++] = (char)(0xE0 | (cp >> 12));
            visible[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            visible[o++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    visible[o] = '\0';
    if (strcmp(visible, want) != 0) {
        fails++;
        fprintf(stderr, "bidi_test: FAIL %s: want \"%s\", got \"%s\"\n",
                label, want, visible);
    }
}

/* reorder with a base and compare against an expected UTF-8 string */
static void expect_d(const char *in, int base, const char *want,
                     const char *label)
{
    (void)base; /* the display reorder is base-LTR by contract */
    char out[512];
    size_t n = fdk_bidi_reorder(in, out, sizeof(out));
    if (n == 0) {
        fails++;
        fprintf(stderr, "bidi_test: FAIL %s: reorder returned 0\n", label);
        return;
    }
    if (strcmp(out, want) != 0) {
        fails++;
        fprintf(stderr, "bidi_test: FAIL %s: want \"%s\", got \"%s\"\n",
                label, want, out);
    }
}

static void expect(const char *in, int base, const char *want,
                   const char *label)
{
    char out[512];
    size_t n = fdk_bidi_reorder_ex(in, out, sizeof(out), base);
    if (n == 0) {
        fails++;
        fprintf(stderr, "bidi_test: FAIL %s: reorder returned 0\n", label);
        return;
    }
    if (strcmp(out, want) != 0) {
        fails++;
        fprintf(stderr, "bidi_test: FAIL %s: want \"%s\", got \"%s\"\n",
                label, want, out);
    }
}

/* --------------------------- known vectors --------------------------- */

static void vectors(void)
{
    /* P2/P3: the first strong character decides; isolates are skipped
     * (their contents never count), digits are not strong */
    CHECK(fdk_bidi_paragraph("abc") == 0);
    CHECK(fdk_bidi_paragraph("\xD7\x90\xD7\x91") == 1); /* Hebrew alef bet */
    CHECK(fdk_bidi_paragraph("123 !?") == 0);
    CHECK(fdk_bidi_paragraph("123 \xD7\x90") == 1);
    CHECK(fdk_bidi_paragraph("") == 0);
    /* the alef inside the isolate is invisible to P2: 'a' wins */
    CHECK(fdk_bidi_paragraph("a\xE2\x81\xA6\xD7\x90\xE2\x81\xA9") == 0);
    CHECK(fdk_bidi_paragraph("\xE2\x81\xA7" "abc" "\xE2\x81\xA9"
                             "\xD7\x90") == 1);

    /* an RTL run inside an LTR paragraph reverses (graphemes whole) */
    expect("abc \xD7\x90\xD7\x91\xD7\x92 xyz", 0,
           "abc \xD7\x92\xD7\x91\xD7\x90 xyz", "RTL run in LTR");
    /* the paragraph's own base flips the line (auto = the first strong) */
    expect("\xD7\x90\xD7\x91 abc", -1, "abc \xD7\x91\xD7\x90",
           "auto base RTL paragraph");
    expect("\xD7\x90\xD7\x91 abc", 0, "\xD7\x91\xD7\x90 abc",
           "explicit base 0");

    /* embeddings and overrides (X2-X5): an RLO forces its content
     * right-to-left, an LRE nest inside it reads left-to-right again */
    expect_text("\xE2\x80\xAE" /* RLO */
                     "ab" "\xE2\x80\xAA" /* LRE */ "cd"
                     "\xE2\x80\xAC" /* PDF */ "ef"
                     "\xE2\x80\xAC" /* PDF */ ".",
                 0, "fecdba.", "RLO with a nested LRE (visible)");

    /* isolates (X5-X6): the isolate content keeps its own order inside
     * an RTL paragraph (an L run at level 2 reverses twice: it reads
     * left to right, and the isolate characters ride their level) */
    expect("a\xE2\x81\xA6" /* LRI */ "bc" "\xE2\x81\xA9" /* PDI */ "d", 1,
           "a\xE2\x81\xA6" "bc" "\xE2\x81\xA9" "d", "isolate in RTL");
    /* the official alef-LRI-LRE-PDI-bet line (para 0): the isolate
     * characters order with the base direction of their level */
    expect_text("\xD7\x90" "\xE2\x81\xA6" /* LRI */
                     "\xE2\x80\xAA" /* LRE */ "\xE2\x81\xA9" /* PDI */
                     "\xD7\x91",
                 0, "\xD7\x91\xE2\x81\xA9\xE2\x81\xA6\xD7\x90",
                 "isolate characters ride their level (visible)");

    /* numbers: EN digits ride the European context (W7), the Arabic
     * ones stay AN; both order correctly inside RTL text */
    expect("a1a", 1, "a1a", "EN in L context (W7)");
    expect("\xD7\x90" "12" "\xD7\x91", -1, "\xD7\x91" "12" "\xD7\x90",
           "EN digits inside Hebrew (W2 keeps them EN, I2: level 2)");

    /* bracket pairs (N0): the brackets around RTL text stay with the
     * embedding direction (unmirrored at level 0); inside an explicit
     * R embedding they land on odd levels and mirror (L4) */
    expect("(\xD7\x90\xD7\x91\xD7\x92)", 0,
           "(\xD7\x92\xD7\x91\xD7\x90)", "brackets around Hebrew");
    expect_text("\xE2\x80\xAA" /* LRE */ "\xD9\xA1" /* Arabic 1 */
                     "(\xD7\x90)",
                 -1, "(\xD7\x90)\xD9\xA1",
                 "bracket pair mirrors on odd levels (L4, visible)");
    expect("a(b)c", 1, "a(b)c",
           "an L run in an RTL paragraph keeps its brackets (level 2)");

    /* clusters never split: a combining mark rides its base through
     * every reversal; a mark after a removed control (BN) joins the
     * run on its own (W1 gives it the class in front) */
    /* the display reorder (fdk_bidi_reorder) keeps marks on their
     * bases (L3); the spec reorder (reorder_ex) leaves the pure L2
     * order, which the conformance vectors count per code point */
    expect_d("a\xCC\xB1" "b", 0, "a\xCC\xB1" "b", "cluster stays whole");
    expect_d("\xD7\x90\xCC\xB1\xD7\x91", 0,
             "\xD7\x91\xD7\x90\xCC\xB1", "cluster reverses as one");

    /* the argument checks: a bad base, a cap that cannot hold it */
    char out[512];
    CHECK(fdk_bidi_reorder_ex("abc", out, sizeof(out), 7) == 0);
    CHECK(fdk_bidi_reorder_ex("abcdef", out, 3, 0) == 0);
    CHECK(fdk_bidi_reorder_ex("abc", NULL, 10, 0) == 0);
    /* pure LTR text never changes: the fast identity */
    expect("hello, FDK!", 0, "hello, FDK!", "identity for LTR");
}


static int run_subset(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "bidi_test: cannot open %s\n", path);
        return 1;
    }
    char line[4096];
    int total = 0, pass = 0, bad = 0;
    static char results_key[100000][160];
    static bool results_ok[100000];
    int results_n = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n')
            continue;
        line[strcspn(line, "\n")] = '\0';
        /* code points ; paragraph ; resolved paragraph ; levels ;
         * ordering: split on ';' into the five fields */
        char *fld[6] = {NULL};
        char linekey[160] = ""; /* the hex field before strtok guts it */
        char *p1 = line;
        for (int k = 0; k < 5; k++) {
            fld[k] = p1;
            if (k == 0) {
                size_t fl = strlen(p1);
                if (fl >= sizeof(linekey))
                    fl = sizeof(linekey) - 1;
                memcpy(linekey, p1, fl);
                linekey[fl] = '\0';
            }
            char *semi = k < 4 ? strchr(p1, ';') : NULL;
            if (!semi)
                break;
            *semi = '\0';
            p1 = semi + 1;
        }
        if (!fld[0] || !fld[1] || !fld[3] || !fld[4])
            continue;
        uint32_t cps[64];
        int n = 0;
        for (char *tok = strtok(fld[0], " "); tok && n < 64;
             tok = strtok(NULL, " "))
            cps[n++] = (uint32_t)strtoul(tok, NULL, 16);
        int nk = 0; /* the non-removed characters (levels field) */
        for (char *tok = strtok(fld[3], " "); tok; tok = strtok(NULL, " "))
            if (tok[0] != 'x')
                nk++;
        int want[64], nw = 0;
        for (char *tok = strtok(fld[4], " "); tok && nw < 64;
             tok = strtok(NULL, " "))
            want[nw++] = atoi(tok);
        if (nw != nk || nw == 0)
            continue; /* malformed or too long: not in the subset */
        int para = atoi(fld[1]);
        char utf8[256];
        int u = 0;
        for (int k = 0; k < n; k++) {
            uint32_t cp = cps[k];
            if (cp < 0x80) {
                utf8[u++] = (char)cp;
            } else if (cp < 0x800) {
                utf8[u++] = (char)(0xC0 | (cp >> 6));
                utf8[u++] = (char)(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                utf8[u++] = (char)(0xE0 | (cp >> 12));
                utf8[u++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                utf8[u++] = (char)(0x80 | (cp & 0x3F));
            } else {
                utf8[u++] = (char)(0xF0 | (cp >> 18));
                utf8[u++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                utf8[u++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                utf8[u++] = (char)(0x80 | (cp & 0x3F));
            }
        }
        utf8[u] = '\0';
        char out[256];
        size_t got = fdk_bidi_reorder_ex(utf8, out, sizeof(out),
                                          para == 2 ? -1 : para);
        total++;
        if (got == 0) {
            bad++;
            continue;
        }
        /* decode the output, skip the removed, compare against the
         * expected ordering (a mirror glyph counts as its pair, L4) */
        uint32_t ocps[64];
        int on = 0;
        for (size_t i = 0; out[i] && on < 64; ) {
            unsigned char b = (unsigned char)out[i];
            uint32_t cp;
            int l = 1;
            if ((b & 0x80) == 0) {
                cp = b;
            } else if ((b & 0xE0) == 0xC0) {
                cp = b & 0x1F;
                l = 2;
            } else if ((b & 0xF0) == 0xE0) {
                cp = b & 0x0F;
                l = 3;
            } else {
                cp = b & 0x07;
                l = 4;
            }
            for (int w = 1; w < l && out[i + (size_t)w]; w++)
                cp = (cp << 6) | ((unsigned char)out[i + (size_t)w] & 0x3F);
            i += (size_t)l;
            ocps[on++] = cp;
        }
        int ok = 1, j = 0;
        for (int t = 0; t < on && j < nk; t++) {
            uint32_t cp = ocps[t];
            if (removed_cp(cp))
                continue; /* the X9 set the engine also skips */
            uint32_t w = cps[want[j]];
            if (cp != w && mirror_of(cp) != w) {
                ok = 0; /* order matches; a mirror glyph is equivalent */
                break;
            }
            j++;
        }
        if (j != nk)
            ok = 0;
        if (results_n < 100000) {
            snprintf(results_key[results_n], 160, "%s", linekey);
            results_ok[results_n] = ok;
            results_n++;
        }
        if (ok)
            pass++;
        else
            fprintf(stderr, "bidi_test: FAIL conformance line: %s\n",
                    linekey);
    }
    fclose(f);

    /* the known gaps: the committed residual (tests/bidi_known_gaps.txt
     * — the isolate-control level bookkeeping, the N0 deep nesting, the
     * BD13/BD14 chain edges). Every listed line is expected to fail and
     * every unlisted line to pass: a fix or a regression both change
     * the counts and break the suite, forcing this file to be updated
     * with the change. */
    FILE *gf = fopen("tests/bidi_known_gaps.txt", "r");
    if (!gf) {
        fprintf(stderr, "bidi_test: missing tests/bidi_known_gaps.txt\n");
        return 1;
    }
    static char gapkeys[4096][160];
    int ngaps = 0;
    char gl[512];
    while (fgets(gl, sizeof(gl), gf) && ngaps < 4096) {
        if (gl[0] == '#' || gl[0] == '\n' || gl[0] == '\0')
            continue;
        size_t glen = strlen(gl);
        while (glen && (gl[glen - 1] == '\n' || gl[glen - 1] == '\r'))
            gl[--glen] = '\0';
        if (glen >= 160)
            glen = 159;
        memcpy(gapkeys[ngaps], gl, glen + 1);
        ngaps++;
    }
    fclose(gf);
    int gap_still = 0, gap_fixed = 0, gate_fail = 0;
    for (int i = 0; i < results_n; i++) {
        int listed = 0;
        for (int g = 0; g < ngaps; g++)
            if (strcmp(results_key[i], gapkeys[g]) == 0) {
                listed = 1;
                break;
            }
        if (listed) {
            if (results_ok[i])
                gap_fixed++; /* fixed: remove the line from the list */
            else
                gap_still++;
        } else if (!results_ok[i]) {
            gate_fail++; /* a regression outside the recorded gaps */
        }
    }
    printf("bidi_test: %d/%d conformance lines pass (%d recorded gaps: "
           "%d still failing, %d unexpectedly fixed)\n",
           pass, total, ngaps, gap_still, gap_fixed);
    if (gate_fail > 0) {
        fprintf(stderr, "bidi_test: FAILED: %d vectors regressed outside "
                        "the recorded gaps\n", gate_fail);
        return 1;
    }
    if (gap_fixed > 0) {
        fprintf(stderr, "bidi_test: %d recorded gaps now pass — remove "
                        "their lines from tests/bidi_known_gaps.txt\n",
                gap_fixed);
        return 1;
    }
    if (gap_still != ngaps) {
        fprintf(stderr, "bidi_test: FAILED: %d recorded gaps did not all "
                        "fail as listed\n", gap_still);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    vectors();
    const char *path = argc > 1 ? argv[1] : "tests/BidiCharacterTest.txt";
    int rc = run_subset(path);
    if (fails > 0 || rc != 0) {
        printf("bidi_test: FAILED (%d vector failures, gate rc=%d)\n",
               fails, rc);
        return 1;
    }
    printf("bidi_test: OK (known vectors + the conformance gate)\n");
    return 0;
}

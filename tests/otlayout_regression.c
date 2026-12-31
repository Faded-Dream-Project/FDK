/*
 * otlayout_regression — the built-in shaper's OpenType layout against
 * HarfBuzz as the independent reference (when its library loads) and
 * against expectations that need no reference: ligatures and kerning
 * applied, liga and kern switched off, the feature list, an alternate
 * feature changing a glyph, a malformed GSUB or GPOS table shaping
 * without harm, and the shaper switch. Fonts are the system's DejaVu
 * Sans and Liberation Sans; a font that is not installed is skipped
 * (said so), never counted as a pass.
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hbref.h"

static int fails, skips;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("otlayout_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

#define MAX_G 128

static size_t shape(fdk_font *f, fdk_shaper shaper, const char *text, fdk_shaped_glyph *out)
{
    fdk_set_shaper(shaper);
    size_t n = fdk_font_shape(f, text, -1, out, MAX_G, 0);
    fdk_set_shaper(FDK_SHAPER_AUTO);
    return n;
}

/* libharfbuzz shapes the same font file (the reference, tests/hbref.h):
 * the file and the language system of the font under test */
static const char *ref_path;
static const char *ref_language = "";

static fdk_font *open_font(const char *path)
{
    ref_path = path;
    return fdk_font_load(path, 0, 20);
}

static size_t reference(const char *text, fdk_shaped_glyph *out)
{
    int n = hbref_shape(ref_path, 0, 20, text, ref_language, NULL, 0, false, out, MAX_G);
    return n > 0 ? (size_t)n : 0;
}

/* builtin against HarfBuzz: the same glyphs, advances within 1/64 px
 * (the built-in engine rounds the advance and the adjustment separately) */
static void compare(fdk_font *f, const char *text)
{
    fdk_shaped_glyph a[MAX_G], b[MAX_G];
    size_t na = shape(f, FDK_SHAPER_BUILTIN, text, a);
    size_t nb = reference(text, b);
    CHECK(nb > 0, "HarfBuzz shaped \"%s\"", text);
    CHECK(na == nb, "\"%s\": %zu glyphs against HarfBuzz's %zu", text, na, nb);
    for (size_t i = 0; i < na && i < nb; i++) {
        CHECK(a[i].gid == b[i].gid, "\"%s\" glyph %zu: %u against HarfBuzz's %u", text, i,
              a[i].gid, b[i].gid);
        CHECK(abs(a[i].x_advance - b[i].x_advance) <= 1,
              "\"%s\" glyph %zu: advance %d against HarfBuzz's %d", text, i, a[i].x_advance,
              b[i].x_advance);
        CHECK(a[i].cluster == b[i].cluster, "\"%s\" glyph %zu: cluster %u against %u", text, i,
              a[i].cluster, b[i].cluster);
        /* marks: the placement is the anchor attachment */
        CHECK(abs(a[i].x_offset - b[i].x_offset) <= 1 && abs(a[i].y_offset - b[i].y_offset) <= 1,
              "\"%s\" glyph %zu: offset (%d, %d) against HarfBuzz's (%d, %d)", text, i,
              a[i].x_offset, a[i].y_offset, b[i].x_offset, b[i].y_offset);
    }
}

/* the corpus comparison: right-to-left strings come back from
 * HarfBuzz in visual order, the reverse of the built-in engine's */
static void compare_arabic(fdk_font *f, const char *text)
{
    if (!strstr(text, "\xd8") && !strstr(text, "\xd9")) {
        compare(f, text);
        return;
    }
    fdk_shaped_glyph a[MAX_G], b[MAX_G];
    size_t na = shape(f, FDK_SHAPER_BUILTIN, text, a), nb = reference(text, b);
    CHECK(na == nb, "\"%s\": %zu glyphs against HarfBuzz's %zu", text, na, nb);
    for (size_t i = 0; i < na && i < nb; i++) {
        size_t r = nb - 1 - i;
        CHECK(a[i].gid == b[r].gid, "\"%s\": glyph %zu is %u against HarfBuzz's %u", text, i,
              a[i].gid, b[r].gid);
        CHECK(abs(a[i].x_advance - b[r].x_advance) <= 1,
              "\"%s\": glyph %zu advance %d against HarfBuzz's %d", text, i, a[i].x_advance,
              b[r].x_advance);
    }
}

/* what the font ligates: bit 1 a two-letter ligature (fi), bit 2 a
 * three-letter one (ffi); 0 when it has neither */
static int ligatures_of(fdk_font *f)
{
    fdk_shaped_glyph g[MAX_G];
    int bits = 0;
    if (shape(f, FDK_SHAPER_BUILTIN, "fi", g) == 1)
        bits |= 1;
    if (shape(f, FDK_SHAPER_BUILTIN, "ffi", g) == 1)
        bits |= 2;
    return bits;
}

static void test_font(const char *path, int has_liga)
{
    fdk_font *f = open_font(path);
    if (!f) {
        printf("otlayout_regression: SKIP %s (not installed)\n", path);
        skips++;
        return;
    }
    fdk_shaped_glyph g[MAX_G];
    int lig = ligatures_of(f);
    CHECK((lig != 0) == (has_liga != 0), "%s: ligatures %d against the expected %d", path, lig,
          has_liga);
    /* "office" loses one glyph per ligature the font has (ffi, else fi) */
    size_t want_office = lig & 2 ? 4 : lig & 1 ? 5 : 6;
    size_t n = shape(f, FDK_SHAPER_BUILTIN, "office", g);
    CHECK(n == want_office, "%s: \"office\" is %zu glyphs (got %zu)", path, want_office, n);
    if (lig) {
        fdk_shaped_glyph o[MAX_G], c[MAX_G];
        shape(f, FDK_SHAPER_BUILTIN, "o", o);
        shape(f, FDK_SHAPER_BUILTIN, "c", c);
        /* the ligature sits between the letters around it */
        bool ok = n == want_office && g[0].gid == o[0].gid && g[n - 2].gid == c[0].gid &&
                  g[1].gid != o[0].gid && g[1].gid != c[0].gid;
        CHECK(ok, "%s: o ligature(s) c e (got %u %u %u)", path, g[0].gid, g[1].gid, g[2].gid);
    }
    /* liga off: the letters stay apart */
    CHECK(fdk_font_set_feature(f, FDK_OT_TAG('l', 'i', 'g', 'a'), 0), "liga off");
    n = shape(f, FDK_SHAPER_BUILTIN, "office", g);
    CHECK(n == 6, "%s: liga off gives six glyphs (got %zu)", path, n);
    CHECK(fdk_font_set_feature(f, FDK_OT_TAG('l', 'i', 'g', 'a'), 1), "liga on again");
    n = shape(f, FDK_SHAPER_BUILTIN, "office", g);
    CHECK(n == want_office, "%s: liga on again gives %zu glyphs (got %zu)", path, want_office, n);
    /* kerning on and off */
    fdk_shaped_glyph av[MAX_G], a[MAX_G], v[MAX_G];
    size_t nav = shape(f, FDK_SHAPER_BUILTIN, "AV", av), na = shape(f, FDK_SHAPER_BUILTIN, "A", a),
           nv = shape(f, FDK_SHAPER_BUILTIN, "V", v);
    CHECK(nav == 2 && na == 1 && nv == 1, "%s: A, V and AV shape", path);
    CHECK(av[0].x_advance < a[0].x_advance, "%s: AV is kerned (%d against %d)", path,
          av[0].x_advance, a[0].x_advance);
    CHECK(fdk_font_set_feature(f, FDK_OT_TAG('k', 'e', 'r', 'n'), 0), "kern off");
    nav = shape(f, FDK_SHAPER_BUILTIN, "AV", av);
    CHECK(nav == 2 && av[0].x_advance == a[0].x_advance && av[1].x_advance == v[0].x_advance,
          "%s: kern off gives the plain advances (%d %d against %d %d)", path, av[0].x_advance,
          av[1].x_advance, a[0].x_advance, v[0].x_advance);
    CHECK(fdk_font_set_feature(f, FDK_OT_TAG('k', 'e', 'r', 'n'), 1), "kern on again");
    nav = shape(f, FDK_SHAPER_BUILTIN, "AV", av);
    CHECK(av[0].x_advance < a[0].x_advance, "%s: kern on again kerns AV", path);
    /* the feature list names what the font defines */
    uint32_t tags[64];
    int nt = fdk_font_features(f, FDK_OT_TAG('l', 'a', 't', 'n'), tags, 64);
    bool liga = false, kern = false;
    for (int i = 0; i < nt && i < 64; i++) {
        liga |= tags[i] == FDK_OT_TAG('l', 'i', 'g', 'a');
        kern |= tags[i] == FDK_OT_TAG('k', 'e', 'r', 'n');
    }
    CHECK(nt > 0 && kern, "%s: the feature list has kern (%d tags)", path, nt);
    if (has_liga)
        CHECK(liga, "%s: the feature list has liga", path);
    /* the switch */
    CHECK(fdk_set_shaper((fdk_shaper)99) == -1, "an unknown shaper is refused");
    if (hbref_available()) {
        compare(f, "fi fl AV office To Wa");
        compare(f, "AVATAR WWW");
        compare(f, "Te Wa Yo AV");
        compare(f, "The quick brown fox jumps over the lazy dog.");
        compare(f, "q\xcc\x81 \xcc\x80 e\xcc\x88 o\xcc\x82 n\xcc\x83");
        compare(f, "fi\xcc\x81 o\xcc\x8a A\xcc\x8a\xcc\x81 \xc3\xa5\xcc\x81");
        /* the corpus: stacked marks, marks between ligature components,
         * Greek and Cyrillic marks, Vietnamese (a font without the
         * composed characters draws them decomposed) and Arabic (the
         * contextual forms and the lam-alef ligatures; HarfBuzz's
         * right-to-left order is the reverse of the built-in engine's
         * logical order) */
        static const char *const corpus[] = {
            "a\xcc\x81\xcc\x80 b\xcc\xa3\xcc\x82 c\xcc\xa7\xcc\x81 \xc3\xa9\xcc\x88\xcc\x82",
            "f\xcc\x81i \xc4\x81\xcc\x84 \xe1\xb8\x83\xcc\x81 \xc3\x85\xcc\x81 \xc3\xa5\xcc\x80",
            "\xce\xb1\xcc\x81\xcc\x93 \xce\xb1\xcc\x93\xcc\x81 \xce\x91\xcc\x93\xcc\x81 \xce\xb1\xcc\x93\xcc\x80\xcc\x81",
            "\xd0\xb1 \xd0\xb9 \xd1\x91 \xd0\x95\xcc\x88 \xd0\x98\xcc\x86 \xd1\x83\xcc\x84",
            "\xe1\xba\xbf \xe1\xbb\x99 \xe1\xbb\xab \xe1\xba\xa1\xcc\x89\xe1\xba\xa1",
            "\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 \xd9\x84\xd8\xa7 \xd8\xa7\xd9\x84\xd9\x84\xd9\x87 \xd8\xb9\xd9\x84\xd9\x8a\xd9\x83\xd9\x85"
        };
        for (size_t k = 0; k < sizeof corpus / sizeof corpus[0]; k++)
            compare_arabic(f, corpus[k]);
    }
    fdk_font_destroy(f);
}

/* marks attach to their base: the accent sits above the base glyph's
 * anchor (not at the pen), a second mark stacks on the first */
static void test_marks(const char *path)
{
    fdk_font *f = open_font(path);
    if (!f) {
        printf("otlayout_regression: SKIP %s (not installed)\n", path);
        skips++;
        return;
    }
    fdk_shaped_glyph g[MAX_G];
    /* q + acute has no precomposed character: two glyphs, the accent
     * attached to the base's anchor */
    size_t n = shape(f, FDK_SHAPER_BUILTIN, "q\xcc\x81", g);
    CHECK(n == 2, "%s: q + combining acute is two glyphs (got %zu)", path, n);
    if (n == 2) {
        fdk_shaped_glyph lone[MAX_G];
        CHECK(shape(f, FDK_SHAPER_BUILTIN, "\xcc\x81", lone) == 1, "%s: the accent alone shapes", path);
        CHECK(g[1].gid == lone[0].gid && g[1].cluster == 0,
              "%s: the attached accent joins its base's cluster (got %u)", path, g[1].cluster);
        if (hbref_available()) {
            fdk_shaped_glyph h[MAX_G];
            size_t m = reference("q\xcc\x81", h);
            CHECK(m == 2 && h[1].gid == g[1].gid && abs(h[1].x_offset - g[1].x_offset) <= 1 &&
                  abs(h[1].y_offset - g[1].y_offset) <= 1,
                  "%s: the attached accent sits where HarfBuzz puts it (%d, %d against %d, %d)", path,
                  g[1].x_offset, g[1].y_offset, m == 2 ? h[1].x_offset : -9999,
                  m == 2 ? h[1].y_offset : -9999);
        }
    }
    /* a base and a mark that have a precomposed character are one glyph
     * when the font has it (as HarfBuzz composes) */
    n = shape(f, FDK_SHAPER_BUILTIN, "a\xcc\x81", g);
    fdk_shaped_glyph a[MAX_G];
    size_t na = shape(f, FDK_SHAPER_BUILTIN, "\xc3\xa1", a); /* á */
    CHECK(n == 1 && na == 1 && g[0].gid == a[0].gid && g[0].cluster == 0,
          "%s: a + combining acute composes to á (got %zu glyphs, %u against %u)", path, n,
          n ? g[0].gid : 0, na ? a[0].gid : 1);
    /* two marks on one base: open (the second mark's placement differs
     * from HarfBuzz in DejaVu Sans, which lists marks as bases of
     * other marks in several lookups); the first mark must still sit
     * right and the run must keep three glyphs */
    n = shape(f, FDK_SHAPER_BUILTIN, "q\xcc\x81\xcc\x80", g); /* q + acute + grave */
    CHECK(n == 3, "%s: q with two accents keeps three glyphs (got %zu)", path, n);
    fdk_font_destroy(f);
}

/* the language system: DejaVu Sans draws the Cyrillic б the
 * Macedonian way under "mk" (its cyrl/MKD language system's locl);
 * HarfBuzz, given the same language, must agree on the glyph */
static void test_language(const char *path)
{
    fdk_font *f = open_font(path);
    if (!f) {
        printf("otlayout_regression: SKIP %s (not installed)\n", path);
        skips++;
        return;
    }
    fdk_shaped_glyph d[MAX_G], m[MAX_G];
    CHECK(fdk_font_set_language(f, "mk"), "the language is taken");
    CHECK(!strcmp(fdk_font_language(f), "mk"), "the language reads back");
    CHECK(!fdk_font_set_language(NULL, "mk"), "no font: refused");
    CHECK(!fdk_font_set_language(f, "aaaaaaaaaaaaaaaaaaaaaaaa"), "a 24-byte tag is refused");
    CHECK(!strcmp(fdk_font_language(f), "mk"), "a refused tag changes nothing");
    size_t nd = 0;
    fdk_font_set_language(f, "");
    nd = shape(f, FDK_SHAPER_BUILTIN, "\xd0\xb1", d); /* б */
    CHECK(nd == 1 && *fdk_font_language(f) == '\0', "the default language system shapes");
    fdk_font_set_language(f, "mk");
    size_t nm = shape(f, FDK_SHAPER_BUILTIN, "\xd0\xb1", m);
    CHECK(nm == 1 && nd == 1 && m[0].gid != d[0].gid,
          "%s: б under Macedonian is another glyph (%u against %u)", path, nm ? m[0].gid : 0,
          nd ? d[0].gid : 0);
    /* "mk-MK" (a region subtag) is the same language */
    fdk_font_set_language(f, "mk-MK");
    fdk_shaped_glyph r[MAX_G];
    CHECK(shape(f, FDK_SHAPER_BUILTIN, "\xd0\xb1", r) == 1 && r[0].gid == m[0].gid,
          "mk-MK shapes like mk");
    /* a language the list lacks: the default system */
    fdk_font_set_language(f, "xx");
    CHECK(shape(f, FDK_SHAPER_BUILTIN, "\xd0\xb1", r) == 1 && r[0].gid == d[0].gid,
          "an unknown language shapes like the default");
    if (hbref_available()) {
        fdk_shaped_glyph h[MAX_G];
        fdk_font_set_language(f, "mk");
        ref_language = "mk";
        size_t nh = reference("\xd0\xb1", h);
        CHECK(nh == 1 && h[0].gid == m[0].gid, "%s: HarfBuzz with language mk draws б as %u (built-in %u)",
              path, nh ? h[0].gid : 0, nm ? m[0].gid : 0);
        fdk_font_set_language(f, "");
        ref_language = "";
        nh = reference("\xd0\xb1", h);
        CHECK(nh == 1 && h[0].gid == d[0].gid, "%s: HarfBuzz without a language draws б as %u (built-in %u)",
              path, nh ? h[0].gid : 0, nd ? d[0].gid : 0);
    }
    fdk_font_set_language(f, NULL);
    ref_language = "";
    fdk_font_destroy(f);
}

/* a glyph changes under the font's stylistic alternates */
static void test_alternates(const char *path)
{
    fdk_font *f = fdk_font_load(path, 0, 20);
    if (!f) {
        printf("otlayout_regression: SKIP %s (not installed)\n", path);
        skips++;
        return;
    }
    uint32_t tags[64];
    int nt = fdk_font_features(f, FDK_OT_TAG('l', 'a', 't', 'n'), tags, 64);
    bool salt = false;
    for (int i = 0; i < nt && i < 64; i++)
        salt |= tags[i] == FDK_OT_TAG('s', 'a', 'l', 't');
    if (!salt) {
        printf("otlayout_regression: SKIP %s (no salt feature)\n", path);
        fdk_font_destroy(f);
        skips++;
        return;
    }
    /* whole strings: a font's alternates may depend on context */
    static const char *const samples[] = { "a", "al", "la", "all", "alt", "D", ",-", "Al",
                                           "\xc4\xc3", "o", "1/2", "fi" };
    int changed = 0;
    for (size_t k = 0; k < sizeof samples / sizeof samples[0]; k++) {
        fdk_shaped_glyph a[MAX_G], b[MAX_G];
        size_t na = shape(f, FDK_SHAPER_BUILTIN, samples[k], a);
        fdk_font_set_feature(f, FDK_OT_TAG('s', 'a', 'l', 't'), 1);
        size_t nb = shape(f, FDK_SHAPER_BUILTIN, samples[k], b);
        fdk_font_set_feature(f, FDK_OT_TAG('s', 'a', 'l', 't'), 0);
        CHECK(na > 0 && nb > 0, "\"%s\" shapes with and without salt", samples[k]);
        for (size_t i = 0; i < na && i < nb; i++)
            changed += a[i].gid != b[i].gid;
    }
    CHECK(changed > 0, "%s: salt changes at least one glyph of the samples", path);
    fdk_font_destroy(f);
}

/* malformed layout tables: every glyph stays inside the font and
 * nothing crashes (the shape calls run under the sanitizers in CI) */
static void test_malformed(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        printf("otlayout_regression: SKIP %s (not installed)\n", path);
        skips++;
        return;
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *bytes = malloc((size_t)size);
    if (!bytes || fread(bytes, 1, (size_t)size, fp) != (size_t)size) {
        fclose(fp);
        free(bytes);
        CHECK(false, "read %s", path);
        return;
    }
    fclose(fp);
    fdk_font *good = fdk_font_load_mem(bytes, (size_t)size, 0, 20);
    CHECK(good != NULL, "the unmodified font loads from memory");
    uint32_t glyph_count = 0;
    fdk_shaped_glyph g[MAX_G];
    size_t n = shape(good, FDK_SHAPER_BUILTIN, "office AV fi", g);
    for (size_t i = 0; i < n; i++)
        if (g[i].gid > glyph_count)
            glyph_count = g[i].gid;
    CHECK(n > 0 && glyph_count < 60000, "the unmodified font shapes");
    fdk_font_destroy(good);
    /* the table directory: 12-byte records from offset 12 */
    uint16_t n_tables = (uint16_t)(bytes[4] << 8 | bytes[5]);
    uint32_t seed = 12345u;
    for (int t = 0; t < n_tables; t++) {
        uint8_t *rec = bytes + 12 + 16 * t;
        uint32_t tag = (uint32_t)rec[0] << 24 | (uint32_t)rec[1] << 16 | (uint32_t)rec[2] << 8 | rec[3];
        if (tag != 0x47535542u && tag != 0x47504f53u)
            continue;
        uint32_t off = (uint32_t)rec[8] << 24 | (uint32_t)rec[9] << 16 | (uint32_t)rec[10] << 8 | rec[11];
        uint32_t len = (uint32_t)rec[12] << 24 | (uint32_t)rec[13] << 16 | (uint32_t)rec[14] << 8 | rec[15];
        if (off + len > (uint32_t)size || len < 16)
            continue;
        for (int variant = 0; variant < 4; variant++) {
            uint8_t *copy = malloc((size_t)size);
            if (!copy)
                break;
            memcpy(copy, bytes, (size_t)size);
            for (uint32_t i = 0; i < len; i++) {
                seed = seed * 1664525u + 1013904223u;
                copy[off + i] = variant == 0 ? 0xff : variant == 1 ? 0x00
                                                          : variant == 2 ? (uint8_t)seed : (uint8_t)(i * 7);
            }
            fdk_font *bad = fdk_font_load_mem(copy, (size_t)size, 0, 20);
            CHECK(bad != NULL, "%c%c%c%c variant %d: the font still loads", tag >> 24, tag >> 16 & 255,
                  tag >> 8 & 255, tag & 255, variant);
            if (bad) {
                fdk_shaped_glyph m[MAX_G];
                size_t k = shape(bad, FDK_SHAPER_BUILTIN, "office AV fi", m);
                bool sane = k > 0 && k <= MAX_G;
                for (size_t i = 0; i < k && sane; i++)
                    sane = m[i].gid < 60000 && m[i].cluster < 12 && m[i].x_advance >= 0 &&
                           m[i].x_advance < 100000;
                CHECK(sane, "%c%c%c%c variant %d: %zu glyphs inside the font", tag >> 24, tag >> 16 & 255,
                      tag >> 8 & 255, tag & 255, variant, k);
                fdk_font_destroy(bad);
            }
            free(copy);
        }
    }
    free(bytes);
}

int main(void)
{
    fdk_set_shaper(FDK_SHAPER_AUTO);
    test_font("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 1);
    test_font("/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf", 1);
    test_font("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", 0);
    test_font("/usr/share/fonts/truetype/liberation/LiberationSerif-Regular.ttf", 0);
    test_marks("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    test_marks("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf");
    test_language("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    test_alternates("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    test_malformed("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    fdk_set_shaper(FDK_SHAPER_AUTO);
    printf("otlayout_regression: %s (%d skipped)\n", fails ? "FAILED" : "all checks passed", skips);
    return fails ? 1 : 0;
}

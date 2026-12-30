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

/* builtin against HarfBuzz: the same glyphs, advances within 1/64 px
 * (the built-in engine rounds the advance and the adjustment separately) */
static void compare(fdk_font *f, const char *text)
{
    fdk_shaped_glyph a[MAX_G], b[MAX_G];
    size_t na = shape(f, FDK_SHAPER_BUILTIN, text, a);
    size_t nb = shape(f, FDK_SHAPER_HARFBUZZ, text, b);
    CHECK(nb > 0 && fdk_shaper_last() == FDK_SHAPER_HARFBUZZ, "HarfBuzz shaped \"%s\"", text);
    CHECK(na == nb, "\"%s\": %zu glyphs against HarfBuzz's %zu", text, na, nb);
    for (size_t i = 0; i < na && i < nb; i++) {
        CHECK(a[i].gid == b[i].gid, "\"%s\" glyph %zu: %u against HarfBuzz's %u", text, i,
              a[i].gid, b[i].gid);
        CHECK(abs(a[i].x_advance - b[i].x_advance) <= 1,
              "\"%s\" glyph %zu: advance %d against HarfBuzz's %d", text, i, a[i].x_advance,
              b[i].x_advance);
        CHECK(a[i].cluster == b[i].cluster, "\"%s\" glyph %zu: cluster %u against %u", text, i,
              a[i].cluster, b[i].cluster);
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
    fdk_font *f = fdk_font_load(path, 0, 20);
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
    if (fdk_harfbuzz_available()) {
        compare(f, "fi fl AV office To Wa");
        compare(f, "AVATAR WWW");
        compare(f, "Te Wa Yo AV");
        compare(f, "The quick brown fox jumps over the lazy dog.");
    }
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
    test_alternates("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    test_malformed("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    fdk_set_shaper(FDK_SHAPER_AUTO);
    printf("otlayout_regression: %s (%d skipped)\n", fails ? "FAILED" : "all checks passed", skips);
    return fails ? 1 : 0;
}

/*
 * emoji_layouts_regression — colour bitmap glyphs through every CBLC
 * index subtable and CBDT image format, on a generated fixture (no
 * system font): tests/gen_emoji_font.py gives glyphs 6..15 eight-pixel
 * bitmaps in strike 20 through index formats 1 to 5 and image formats
 * 17 and 18, and sixteen-pixel bitmaps in strike 40 through image
 * format 19; each bitmap is a solid colour. The test checks, per glyph,
 * the colour of the pixel where the metrics put the bitmap, that the
 * pixels just outside it stay the background, which strike a pixel size
 * selects (the nearest, the larger one on a tie), that a glyph without
 * a bitmap still draws its outline, and that a corrupt index or data
 * table draws nothing harmful.
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_EMOJI_FIXTURE
#define FDK_EMOJI_FIXTURE "build/emoji_layouts.ttf"
#endif

static int fails;

#define CHECK(cond, ...)                                                \
    do {                                                                \
        if (!(cond)) {                                                  \
            fails++;                                                    \
            printf("emoji_layouts_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

/* the fixture's colours, by glyph id minus 6 (strike 20); strike 40
 * has them reversed */
static const unsigned colours[10] = { 0xE01010, 0x10E010, 0x1010E0, 0xE0E010, 0xE010E0,
                                      0x10E0E0, 0xC08010, 0x8010C0, 0x1080C0, 0x80C010 };

static fdk_color pixel(fdk_canvas *cv, int x, int y)
{
    return fdk_canvas_pixels(cv)[y * 96 + x];
}

static bool near(fdk_color c, unsigned rgb)
{
    return abs((int)fdk_color_r(c) - (int)((rgb >> 16) & 255)) <= 2 &&
           abs((int)fdk_color_g(c) - (int)((rgb >> 8) & 255)) <= 2 &&
           abs((int)fdk_color_b(c) - (int)(rgb & 255)) <= 2;
}

/* draw glyph `gid`'s character at (20, 60) with the font at `px` and
 * look where the bitmap should be: size `w`, bearing (bx, by) */
static void check_glyph(fdk_font *f, int gid, int w, int bx, int by, unsigned rgb, const char *what)
{
    char text[8];
    unsigned cp = 0xE000u + (unsigned)(gid - 6);
    text[0] = (char)(0xE0 | (cp >> 12));
    text[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    text[2] = (char)(0x80 | (cp & 0x3F));
    text[3] = 0;
    fdk_canvas *cv = fdk_canvas_create(96, 96);
    CHECK(cv != NULL, "%s: a canvas", what);
    if (!cv)
        return;
    fdk_canvas_clear(cv, 0xFF000000);
    int end = fdk_canvas_draw_text(cv, f, 20, 60, text, -1, 0xFFFFFFFF);
    int left = 20 + bx, top = 60 - by;
    bool ok = true;
    for (int y = 0; y < w; y++)
        for (int x = 0; x < w; x++)
            ok &= near(pixel(cv, left + x, top + y), rgb);
    CHECK(ok, "%s: the %dx%d bitmap at (%d, %d) is coloured #%06x", what, w, w, left, top, rgb);
    /* just outside: the background (the outline is not drawn under a
     * colour glyph) */
    CHECK(pixel(cv, left - 1, top) == 0xFF000000 && pixel(cv, left + w, top + w / 2) == 0xFF000000 &&
              pixel(cv, left + w / 2, top - 1) == 0xFF000000 &&
              pixel(cv, left + w / 2, top + w) == 0xFF000000,
          "%s: the pixels around the bitmap stay the background", what);
    CHECK(end > 20, "%s: the pen advanced (%d)", what, end);
    fdk_canvas_destroy(cv);
}

static void test_strikes(const char *path)
{
    /* strike 20: formats 1/17, 3/17, 2/18, 4/17, 5/18 */
    fdk_font *f = fdk_font_load(path, 0, 20);
    CHECK(f != NULL, "the fixture loads at 20 px");
    if (f) {
        for (int gid = 6; gid < 16; gid++) {
            char what[64];
            snprintf(what, sizeof what, "20 px, glyph %d", gid);
            check_glyph(f, gid, 8, 1, 7, colours[gid - 6], what);
        }
        fdk_font_destroy(f);
    }
    /* strike 40: format 1/19, the colours reversed, bigger bitmaps */
    f = fdk_font_load(path, 0, 40);
    CHECK(f != NULL, "the fixture loads at 40 px");
    if (f) {
        for (int gid = 6; gid < 16; gid++) {
            char what[64];
            snprintf(what, sizeof what, "40 px, glyph %d", gid);
            check_glyph(f, gid, 16, 2, 14, colours[15 - gid], what);
        }
        fdk_font_destroy(f);
    }
    /* the nearest strike wins, the larger one on a tie: 25 px takes
     * strike 20 (scaled by 25/20), 30 px strike 40 (scaled by 30/40) */
    static const int sizes[] = { 25, 30 };
    static const int strike[] = { 20, 40 };
    for (int i = 0; i < 2; i++) {
        f = fdk_font_load(path, 0, sizes[i]);
        if (!f)
            continue;
        fdk_canvas *cv = fdk_canvas_create(96, 96);
        fdk_canvas_clear(cv, 0xFF000000);
        fdk_canvas_draw_text(cv, f, 20, 60, "\xEE\x80\x85", 3, 0xFFFFFFFF); /* glyph 11 */
        /* strike 20: bearing (1, 7), 8 px; strike 40: bearing (2, 14), 16 px */
        double s = sizes[i] / (double)strike[i];
        int w = strike[i] == 20 ? 8 : 16, bx = strike[i] == 20 ? 1 : 2, by = strike[i] == 20 ? 7 : 14;
        int left = 20 + (int)(bx * s), top = 60 - (int)(by * s);
        unsigned rgb = strike[i] == 20 ? colours[11 - 6] : colours[15 - 11];
        bool ok = near(pixel(cv, left + (int)(w * s) / 2, top + (int)(w * s) / 2), rgb);
        CHECK(ok, "%d px: strike %d is used (bitmap colour #%06x)", sizes[i], strike[i], rgb);
        fdk_canvas_destroy(cv);
        fdk_font_destroy(f);
    }
    /* a glyph without a bitmap (A, gid 1) draws its outline */
    f = fdk_font_load(path, 0, 20);
    if (f) {
        fdk_canvas *cv = fdk_canvas_create(96, 96);
        fdk_canvas_clear(cv, 0xFF000000);
        fdk_canvas_draw_text(cv, f, 20, 60, "A", 1, 0xFFFFFFFF);
        int ink = 0;
        for (int i = 0; i < 96 * 96; i++)
            ink += fdk_color_r(fdk_canvas_pixels(cv)[i]) > 40;
        CHECK(ink > 50, "a glyph without a bitmap draws its outline (%d px)", ink);
        fdk_canvas_destroy(cv);
        fdk_font_destroy(f);
    }
}

/* corrupt fixtures: the index and the image data overwritten with four
 * patterns; every glyph still draws without harm (the sanitizers run
 * this too) */
static void test_malformed(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        CHECK(false, "open the fixture");
        return;
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *bytes = malloc((size_t)size);
    if (!bytes || fread(bytes, 1, (size_t)size, fp) != (size_t)size) {
        fclose(fp);
        free(bytes);
        CHECK(false, "read the fixture");
        return;
    }
    fclose(fp);
    uint16_t n_tables = (uint16_t)(bytes[4] << 8 | bytes[5]);
    for (int t = 0; t < n_tables; t++) {
        uint8_t *rec = bytes + 12 + 16 * t;
        uint32_t tag = (uint32_t)rec[0] << 24 | (uint32_t)rec[1] << 16 | (uint32_t)rec[2] << 8 | rec[3];
        if (tag != 0x43424C43u && tag != 0x43424454u)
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
                switch (variant) {
                case 0: copy[off + i] = 0xFF; break;
                case 1: copy[off + i] = 0x00; break;
                case 2: copy[off + i] = (uint8_t)(i * 2654435761u >> 13); break;
                default: copy[off + i] = (uint8_t)i; break;
                }
            }
            fdk_font *f = fdk_font_load_mem(copy, (size_t)size, 0, 20);
            CHECK(f != NULL, "the corrupt fixture (table %d, pattern %d) loads", tag == 0x43424C43u ? 0 : 1, variant);
            if (f) {
                fdk_canvas *cv = fdk_canvas_create(96, 96);
                if (cv) {
                    fdk_canvas_clear(cv, 0xFF000000);
                    fdk_canvas_draw_text(cv, f, 20, 60, "\xEE\x80\x80\xEE\x80\x81\xEE\x80\x82\xEE\x80\x83"
                                                         "\xEE\x80\x84\xEE\x80\x85\xEE\x80\x86\xEE\x80\x87"
                                                         "\xEE\x80\x88\xEE\x80\x89",
                                         30, 0xFFFFFFFF);
                    fdk_canvas_destroy(cv);
                }
                fdk_font_destroy(f);
            }
            free(copy);
        }
    }
    free(bytes);
}

int main(void)
{
    test_strikes(FDK_EMOJI_FIXTURE);
    test_malformed(FDK_EMOJI_FIXTURE);
    printf(fails ? "emoji_layouts_regression: %d failure(s)\n"
                 : "emoji_layouts_regression: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}

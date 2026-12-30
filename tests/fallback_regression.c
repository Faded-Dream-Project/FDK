/*
 * fallback_regression — characters a font lacks come from other fonts:
 * an explicit list, then the system's fonts. Checked with a CJK
 * ideograph and an emoji next to Latin text: the font chosen for each
 * character, the widths (each character advances by its own font's
 * advance), the ink where the fallback glyph stands (not the .notdef
 * box), a colour emoji inside text, measuring the same as drawing, and
 * what stays with the font itself (controls, characters nothing has).
 * Fonts are found through the system enumeration; a kind that is not
 * installed is skipped (said so), never counted as a pass.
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
            printf("fallback_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

#define LATIN "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
#define CJK 0x4E2D   /* 中 */
#define SMILE 0x1F600 /* 😀 */

/* the first installed font that maps the code point (a text face for
 * `text`, an emoji family otherwise); NULL when there is none */
static fdk_font *find_font(uint32_t cp, bool emoji_family)
{
    fdk_font_info infos[512];
    int n = fdk_font_enumerate(infos, 512);
    for (int i = 0; i < n && i < 512; i++) {
        bool emoji = strstr(infos[i].family, "Emoji") != NULL;
        if (emoji != emoji_family)
            continue;
        fdk_font *f = fdk_font_load_px(infos[i].path, 0, 20);
        if (!f)
            continue;
        fdk_font_set_system_fallback(f, false);
        if (!fdk_font_covers(f, cp)) {
            fdk_font_destroy(f);
            continue;
        }
        return f;
    }
    return NULL;
}

static int colour_pixels(fdk_canvas *cv)
{
    const fdk_color *px = fdk_canvas_pixels(cv);
    int w = fdk_canvas_width(cv), h = fdk_canvas_height(cv);
    int n = 0;
    for (int i = 0; i < w * h; i++) {
        int r = fdk_color_r(px[i]), g = fdk_color_g(px[i]), b = fdk_color_b(px[i]);
        int mx = r > g ? r : g, mn = r < g ? r : g;
        if (b > mx)
            mx = b;
        if (b < mn)
            mn = b;
        if (mx - mn > 120)
            n++;
    }
    return n;
}

static int ink_pixels(fdk_canvas *cv, int x0, int x1)
{
    const fdk_color *px = fdk_canvas_pixels(cv);
    int w = fdk_canvas_width(cv), h = fdk_canvas_height(cv);
    int n = 0;
    for (int y = 0; y < h; y++)
        for (int x = x0; x < x1 && x < w; x++)
            if (fdk_color_a(px[y * w + x]) > 0)
                n++;
    return n;
}

/* a transparent canvas: clearing blends, so a new one is made */
static fdk_canvas *blank(fdk_canvas *cv)
{
    fdk_canvas_destroy(cv);
    return fdk_canvas_create(240, 64);
}

static int differing(fdk_canvas *a, fdk_canvas *b)
{
    const fdk_color *pa = fdk_canvas_pixels(a), *pb = fdk_canvas_pixels(b);
    int w = fdk_canvas_width(a), h = fdk_canvas_height(a);
    int w2 = fdk_canvas_width(b), h2 = fdk_canvas_height(b);
    if (w != w2 || h != h2)
        return -1;
    int n = 0;
    for (int i = 0; i < w * h; i++)
        n += pa[i] != pb[i];
    return n;
}

int main(void)
{
    fdk_canvas *cv = fdk_canvas_create(240, 64);
    fdk_font *latin = fdk_font_load_px(LATIN, 0, 20);
    if (!cv || !latin) {
        printf("fallback_regression: SKIP %s (not installed)\n", LATIN);
        return 0;
    }
    fdk_font *cjk = find_font(CJK, false);
    fdk_font *emoji = find_font(SMILE, true);
    if (!cjk) {
        printf("fallback_regression: SKIP CJK font (none installed)\n");
        skips++;
    }
    if (!emoji) {
        printf("fallback_regression: SKIP emoji font (none installed)\n");
        skips++;
    }
    fdk_canvas *ref = fdk_canvas_create(240, 64);

    /* the defaults and the argument checks */
    CHECK(fdk_font_fallback_count(latin) == 0, "no explicit fallbacks by default");
    CHECK(fdk_font_system_fallback(latin), "the system search is on by default");
    CHECK(!fdk_font_set_fallbacks(latin, NULL, 1), "a NULL list with a count is refused");
    CHECK(fdk_font_fallback_count(latin) == 0, "a refused list changes nothing");
    fdk_font *nine[9] = { latin, latin, latin, latin, latin, latin, latin, latin, latin };
    CHECK(!fdk_font_set_fallbacks(latin, nine, 9), "nine fallbacks are refused");
    CHECK(!fdk_font_set_fallbacks(latin, nine, 1), "the font itself as its own fallback is refused");
    CHECK(!fdk_font_set_fallbacks(NULL, NULL, 0), "no font: refused");
    CHECK(!fdk_font_set_system_fallback(NULL, true), "system search without a font: refused");
    CHECK(fdk_font_fallback_count(NULL) == 0, "the count without a font is 0");
    CHECK(!fdk_font_covers(NULL, 'A'), "nothing covers without a font");
    CHECK(fdk_font_for(NULL, 'A') == NULL, "no font for a character without a font");

    /* the font alone: Latin yes, the ideograph no (.notdef) */
    CHECK(fdk_font_set_system_fallback(latin, false), "the system search goes off");
    CHECK(!fdk_font_system_fallback(latin), "the system search is off");
    CHECK(fdk_font_covers(latin, 'A') && fdk_font_for(latin, 'A') == latin, "Latin is the font's own");
    CHECK(!fdk_font_covers(latin, CJK) && fdk_font_for(latin, CJK) == latin,
          "the ideograph is not the font's own");
    int w_notdef = fdk_text_width_266(latin, "\xe4\xb8\xad", 3);
    CHECK(w_notdef > 0, "the .notdef box has an advance (%d)", w_notdef);

    /* the explicit list */
    fdk_font *list[2];
    int n_list = 0;
    if (cjk)
        list[n_list++] = cjk;
    if (emoji)
        list[n_list++] = emoji;
    CHECK(fdk_font_set_fallbacks(latin, list, n_list), "the list is taken");
    CHECK(fdk_font_fallback_count(latin) == n_list, "the count is %d", n_list);
    if (cjk) {
        CHECK(fdk_font_covers(latin, CJK), "the ideograph is covered through the list");
        CHECK(fdk_font_for(latin, CJK) == cjk, "the ideograph comes from the CJK font");
        CHECK(fdk_font_for(latin, 'A') == latin, "Latin still comes from the font itself");
        int wa = fdk_text_width_266(latin, "A", 1);
        int wb = fdk_text_width_266(latin, "B", 1);
        int wz = fdk_text_width_266(cjk, "\xe4\xb8\xad", 3);
        int wabz = fdk_text_width_266(latin, "A\xe4\xb8\xad" "B", 5);
        CHECK(abs(wabz - (wa + wz + wb)) <= 2, "A中B advances %d = A %d + 中 %d + B %d",
              wabz, wa, wz, wb);
        /* the ink where the ideograph stands is not the .notdef box */
        cv = blank(cv);
        ref = blank(ref);
        int end = fdk_canvas_draw_text_266(cv, latin, 64, 40, "A\xe4\xb8\xad" "B", 5, 0xffffffff);
        fdk_canvas_draw_text_266(ref, latin, 64, 40, "A\xe4\xb8\xad" "B", 5, 0xffffffff);
        CHECK(end > 64, "the text draws");
        int x0 = 1 + ((wa + 32) >> 6), x1 = 1 + ((wa + wz + 32) >> 6);
        int ink = ink_pixels(cv, x0, x1);
        CHECK(ink > 40, "ink where the ideograph stands (%d pixels)", ink);
        CHECK(differing(cv, ref) == 0, "the same text draws the same twice");
        fdk_font_set_fallbacks(latin, NULL, 0);
        ref = blank(ref);
        fdk_canvas_draw_text_266(ref, latin, 64, 40, "A\xe4\xb8\xad" "B", 5, 0xffffffff);
        int d = differing(cv, ref);
        CHECK(d > 20, "the fallback glyph differs from the .notdef box (%d pixels)", d);
        fdk_font_set_fallbacks(latin, list, n_list);
        /* a combining mark after the ideograph adds no advance */
        int wmark = fdk_text_width_266(latin, "\xe4\xb8\xad" "\xcc\x81", 5);
        CHECK(abs(wmark - wz) <= 2, "中 + combining acute advances %d like 中 %d", wmark, wz);
    }
    if (emoji) {
        CHECK(fdk_font_for(latin, SMILE) == emoji,
              "the emoji comes from the colour font even though the font maps it");
        cv = blank(cv);
        fdk_canvas_draw_text(cv, latin, 10, 40, "\xf0\x9f\x98\x80", 4, 0xffffffff);
        int cp = colour_pixels(cv);
        CHECK(cp > 20, "the emoji has colour (%d pixels)", cp);
        /* the text selector asks for the font's own monochrome glyph */
        cv = blank(cv);
        fdk_canvas_draw_text(cv, latin, 10, 40, "\xf0\x9f\x98\x80\xef\xb8\x8e", 7, 0xffffffff);
        int cp15 = colour_pixels(cv);
        CHECK(cp15 == 0, "U+FE0E after the emoji keeps it monochrome (%d pixels, shaper %d)", cp15, (int)fdk_shaper_last());
    }
    /* characters nothing has stay with the font */
    CHECK(fdk_font_for(latin, 0xFFFF) == latin && !fdk_font_covers(latin, 0xFFFF),
          "a noncharacter is nobody's");
    CHECK(fdk_font_for(latin, '\n') == latin && fdk_font_for(latin, ' ') == latin,
          "controls and spaces are the font's own");
    /* measuring is drawing */
    if (cjk && emoji) {
        const char *mixed = "Hi \xe4\xb8\xad\xf0\x9f\x98\x80!"
                            "\xe6\x97\xa5 ok";
        cv = blank(cv);
        int pen = fdk_canvas_draw_text_266(cv, latin, 640, 40, mixed, -1, 0xffffffff);
        int width = fdk_text_width_266(latin, mixed, -1);
        CHECK(width > 0 && pen - 640 == width, "the pen moves by the measured width (%d, %d)",
              pen - 640, width);
        CHECK(colour_pixels(cv) > 20, "the emoji inside text has colour");
    }

    /* the system search */
    CHECK(fdk_font_set_fallbacks(latin, NULL, 0), "the list clears");
    CHECK(fdk_font_fallback_count(latin) == 0, "the list is empty");
    CHECK(fdk_font_set_system_fallback(latin, true), "the system search goes on");
    if (cjk) {
        CHECK(fdk_font_covers(latin, CJK), "the ideograph is covered through the system");
        const fdk_font *sys = fdk_font_for(latin, CJK);
        CHECK(sys && sys != latin, "the ideograph comes from a system font");
        cv = blank(cv);
        fdk_canvas_draw_text(cv, latin, 10, 40, "\xe4\xb8\xad", 3, 0xffffffff);
        int x0 = 8, x1 = 10 + fdk_text_width(latin, "\xe4\xb8\xad", 3);
        int ink = ink_pixels(cv, x0, x1);
        CHECK(ink > 40, "ink where the system's ideograph stands (%d pixels)", ink);
        fdk_font_set_system_fallback(latin, false);
        ref = blank(ref);
        fdk_canvas_draw_text(ref, latin, 10, 40, "\xe4\xb8\xad", 3, 0xffffffff);
        CHECK(differing(cv, ref) > 20, "the system glyph differs from the .notdef box");
        fdk_font_set_system_fallback(latin, true);
        /* the second question is answered from the loaded fonts */
        CHECK(fdk_font_for(latin, 0x65E5 /* 日 */) != NULL, "another ideograph is found");
    }
    if (emoji) {
        fdk_font_info info;
        const fdk_font *sys = fdk_font_for(latin, SMILE);
        memset(&info, 0, sizeof(info));
        if (sys)
            fdk_font_get_info(sys, &info);
        CHECK(sys && strstr(info.family, "Emoji"),
              "the emoji comes from a system emoji font (%s)", info.family);
        cv = blank(cv);
        fdk_canvas_draw_text(cv, latin, 10, 40, "\xf0\x9f\x98\x80", 4, 0xffffffff);
        CHECK(colour_pixels(cv) > 20, "the system's emoji has colour");
    }
    CHECK(fdk_font_for(latin, 0xFFFF) == latin && !fdk_font_covers(latin, 0xFFFF),
          "a noncharacter is nobody's, even system-wide");

    fdk_font_destroy(latin);
    fdk_font_destroy(cjk);
    fdk_font_destroy(emoji);
    fdk_canvas_destroy(cv);
    fdk_canvas_destroy(ref);
    fdk_shutdown(); /* releases the system fonts */
    printf("fallback_regression: %s (%d skipped)\n", fails ? "FAILED" : "all checks passed",
           skips);
    return fails ? 1 : 0;
}

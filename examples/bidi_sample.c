/*
 * bidi_sample — the Phase 4 "it works": Unicode in-tree.
 *
 * Shows the base-LTR reorder (Hebrew words read right-to-left inside a
 * Latin line), the grapheme walk (combining marks stay attached), the
 * simple case mapping and the East Asian width — all from FDK's own
 * tables, no ICU, no libicuuc, no libc locale data.
 *
 * Hebrew renders with any font carrying Hebrew glyphs (DejaVu Sans,
 * Noto Sans Hebrew); without them the letters show as tofu boxes but
 * the reorder itself still prints to stdout.
 */
#include <stdio.h>
#include <string.h>

#include "args.h"
#include "fdk/fdk_unicode.h"

#define BG      FDK_RGB(0x14, 0x14, 0x20)
#define FG      FDK_RGB(0xE8, 0xE8, 0xF0)
#define ACCENT  FDK_RGB(0x53, 0xE0, 0xD3)
#define DIM     FDK_RGB(0x50, 0x50, 0x64)

/* logical: "abc שלום def hello שלום" — the Hebrew reads left-to-right
 * in memory (logical order) and must be reversed for display */
static const char *MIXED =
    "abc " "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D" " def hello "
    "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";

/* "a" + U+0301 combining acute: one grapheme cluster, and the Hebrew
 * shin carries its point (U+05B9) through the reversal */
static const char *CLUSTER =
    "a\xCC\x81" " + " "\xD7\xA9\xD6\xB9" " + " "e\xCC\x82";

/* Arabic needs contextual forms on top of the reorder: the shaper
 * picks each letter's isolated/initial/medial/final presentation
 * form (lam-alef takes its mandatory ligature) */
static const char *ARABIC = "abc " "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7"
                            " " "\xD8\xB9\xD8\xA7\xD9\x84\xD9\x85";

static void draw(fdk_canvas *cv, fdk_font *font)
{
    fdk_canvas_clear(cv, BG);
    int lh = fdk_font_line_height(font);
    int y = 50 + fdk_font_ascent(font);

    fdk_canvas_draw_text(cv, font, 24, y, "FDK Unicode in-tree", -1,
                         ACCENT);
    y += lh + 12;

    char visual[256];
    fdk_bidi_reorder(MIXED, visual, sizeof(visual));
    fdk_canvas_draw_text(cv, font, 24, y, "logical (wrong to read):", -1,
                         DIM);
    y += lh;
    fdk_canvas_draw_text(cv, font, 24, y, MIXED, -1, FG);
    y += lh + 6;
    fdk_canvas_draw_text(cv, font, 24, y, "visual (reordered):", -1, DIM);
    y += lh;
    fdk_canvas_draw_text(cv, font, 24, y, visual, -1, FG);
    y += lh + 12;

    fdk_bidi_reorder(CLUSTER, visual, sizeof(visual));
    fdk_canvas_draw_text(cv, font, 24, y, "graphemes:", -1, DIM);
    y += lh;
    fdk_canvas_draw_text(cv, font, 24, y, CLUSTER, -1, FG);
    y += lh + 6;

    /* Arabic: contextual forms first, then the RTL reorder */
    fdk_canvas_draw_text(cv, font, 24, y, "arabic (shaped + RTL):", -1,
                         DIM);
    y += lh;
    char arabic[128], visual2[128];
    size_t sn = fdk_shape_arabic(ARABIC, arabic, sizeof arabic);
    size_t rn = sn ? fdk_bidi_reorder(arabic, visual2, sizeof visual2)
                   : 0;
    fdk_canvas_draw_text(cv, font, 24, y, rn ? visual2 : ARABIC, -1, FG);
    y += lh + 6;

    /* case map a mixed-script sample: é α а z */
    char up[256], low[256];
    const char *sample = "\xC3\xA9\xCE\xB1\xD0\xB0" "z";
    size_t i = 0;
    size_t u = 0, l = 0;
    while (sample[i] && u + 4 < sizeof(up) && l + 4 < sizeof(low)) {
        uint32_t cp = fdk_utf8_next(sample, &i);
        uint32_t uu = fdk_utf8_upper(cp), ll = fdk_utf8_lower(cp);
        if (uu < 0x80)
            up[u++] = (char)uu;
        else if (uu < 0x800) {
            up[u++] = (char)(0xC0 | (uu >> 6));
            up[u++] = (char)(0x80 | (uu & 0x3F));
        }
        if (ll < 0x80)
            low[l++] = (char)ll;
        else if (ll < 0x800) {
            low[l++] = (char)(0xC0 | (ll >> 6));
            low[l++] = (char)(0x80 | (ll & 0x3F));
        }
    }
    up[u] = low[l] = '\0';
    (void)0;
    fdk_canvas_draw_text(cv, font, 24, y, "case map:", -1, DIM);
    y += lh;
    char line[128];
    snprintf(line, sizeof(line), "%.24s / %.32s / %.32s", sample, up, low);
    fdk_canvas_draw_text(cv, font, 24, y, line, -1, FG);
    y += lh + 12;

    fdk_canvas_draw_text(cv, font, 24, y, "width:", -1, DIM);
    y += lh;
    char line2[160];
    snprintf(line2, sizeof(line2),
             "\xE4\xB8\xAD = %d cols, a = %d cols, \xD7\xA9 = %d cols",
             fdk_utf8_width(0x4E2D), fdk_utf8_width('a'),
             fdk_utf8_width(0x05E9));
    fdk_canvas_draw_text(cv, font, 24, y, line2, -1, FG);
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (args.font_size <= 0)
        args.font_size = 28;
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_font *font = args.font ? fdk_font_load(args.font, 0, args.font_size)
                               : fdk_font_load_default(args.font_size);
    if (!font) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_font_info info;
    fdk_font_get_info(font, &info);
    printf("font: %s %s\n", info.family, info.style);

    char visual[256];
    fdk_bidi_reorder(MIXED, visual, sizeof(visual));
    printf("unicode: %s\nlogical: %s\nvisual:  %s\n", "15.0.0", MIXED,
           visual);
    char arabic[128], visual2[128];
    size_t sn = fdk_shape_arabic(ARABIC, arabic, sizeof arabic);
    size_t rn = sn ? fdk_bidi_reorder(arabic, visual2, sizeof visual2)
                   : 0;
    printf("shaped:   %s\n", sn ? arabic : "(overflow)");
    printf("arabic:   %s\n", rn ? visual2 : "(overflow)");
    fflush(stdout);

    fdk_window_desc desc = {
        .width = 560,
        .height = 460,
        .title = "FDK bidi sample",
        .app_id = "org.fadeddream.fdk.bidi",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }

    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        draw(fdk_window_canvas(win), font);
        fdk_window_present(win);
        presented++;

        if (args.frames > 0 && !args.wait_close
            && presented >= args.frames)
            break;
        if (args.dump && args.dump[0] && presented == 1) {
            fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump);
            break;
        }
        if (!fdk_wait_event(&ev, -1))
            continue;
        (void)ev;
    }
    fdk_window_destroy(win);
    fdk_font_destroy(font);
    fdk_shutdown();
    return 0;
}

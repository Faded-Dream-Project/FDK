/*
 * font_fallback.c — one font, many scripts. Every row is drawn with the
 * same default font; the characters it does not have (a CJK ideograph,
 * kana, Hangul, an emoji) come from the system's fonts, chosen the first
 * time they are needed. The label at the right names the font that draws
 * the row's first fallback character; the terminal lists the same. The
 * Arabic and Devanagari rows go through the text pipeline's shaping
 * (presentation forms, reordering) before they are drawn.
 *
 *   --frames N     draw N frames and exit        --dump FILE.ppm
 */
#include <fdk/fdk_unicode.h>

#include "args.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name;
    const char *text;
    uint32_t probe; /* the character the fallback font is named for */
} row;

static const row rows[] = {
    { "Latin", "The quick brown fox jumps over the lazy dog.", 0 },
    { "Chinese", "\xe4\xb8\xad\xe6\x96\x87 \xe6\xb1\x89\xe5\xad\x97 \xe6\xb8\xb2\xe8\xa9\xa6",
      0x4E2D /* 中 */ },
    { "Japanese", "\xe3\x81\x93\xe3\x82\x93\xe3\x81\xab\xe3\x81\xa1\xe3\x81\xaf \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e",
      0x3053 /* こ */ },
    { "Korean", "\xed\x95\x9c\xea\xb8\x80 \xed\x8c\x8c\xec\x9d\xb4\xec\x8d\xac", 0xD55C /* 한 */ },
    { "Greek and Cyrillic", "\xce\x93\xce\xb5\xce\xb9\xce\xac \xcf\x83\xce\xbf\xcf\x85 \xce\xba\xcf\x8c\xcf\x83\xce\xbc\xce\xbf \xe2\x80\x94 \xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82, \xd0\xbc\xd0\xb8\xd1\x80",
      0x0393 },
    { "Arabic (shaped, right to left)", "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 \xd8\xa8\xd8\xa7\xd9\x84\xd8\xb9\xd8\xa7\xd9\x84\xd9\x85", 0x0645 },
    { "Devanagari (shaped)", "\xe0\xa4\xa8\xe0\xa4\xae\xe0\xa4\xb8\xe0\xa5\x8d\xe0\xa4\xa4\xe0\xa5\x87 \xe0\xa4\xa6\xe0\xa5\x81\xe0\xa4\xa8\xe0\xa4\xbf\xe0\xa4\xaf\xe0\xa4\xbe", 0x0928 },
    { "Emoji", "Hello \xf0\x9f\x98\x80 \xf0\x9f\x8e\x89 \xf0\x9f\x8c\x8d \xf0\x9f\x9a\x80", 0x1F600 },
    { "Mixed", "Caf\xc3\xa9 \xe2\x80\x94 \xe4\xb8\xad\xe6\x96\x87 \xe2\x80\x94 \xd0\xbf\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82 \xe2\x80\x94 \xf0\x9f\x98\x80",
      0x4E2D },
};

/* logical order to the visual order the drawing takes: Arabic
 * presentation forms, Indic syllables, then the bidi reordering (each
 * step in its own buffer: a shaper must not read what it writes) */
typedef struct {
    char shaped[256], indic[256], visual[256];
} shaped_line;

static const char *visual(const char *logical, shaped_line *b)
{
    size_t n = strlen(logical);
    if (n >= sizeof b->shaped)
        return logical;
    const char *work = logical;
    size_t k = fdk_shape_arabic(logical, b->shaped, sizeof b->shaped);
    if (k)
        work = b->shaped;
    k = fdk_shape_indic(work, b->indic, sizeof b->indic);
    if (k)
        work = b->indic;
    k = fdk_bidi_reorder_ex(work, b->visual, sizeof b->visual, fdk_bidi_paragraph(work));
    return k ? b->visual : logical;
}

static const char *family_of(const fdk_font *f)
{
    static fdk_font_info info;
    fdk_font_get_info(f, &info);
    return info.family;
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc desc = {
        .title = "FDK font fallback",
        .width = 760,
        .height = 410,
        .app_id = "org.fadeddream.fdk.font_fallback",
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_font *font = fdk_font_load_default_px(22);
    fdk_font *label = fdk_font_load_default_px(12);
    fdk_canvas *cv = fdk_window_canvas(win);
    fdk_canvas_clear(cv, FDK_RGB(0x1c, 0x1c, 0x24));

    int n_rows = (int)(sizeof rows / sizeof rows[0]);
    int row_h = 40;
    for (int r = 0; r < n_rows; r++) {
        int y = 34 + r * row_h;
        shaped_line line;
        fdk_canvas_draw_text(cv, font, 16, y, visual(rows[r].text, &line), -1,
                             FDK_RGB(0xf0, 0xf0, 0xf0));
        fdk_canvas_draw_text(cv, label, 16, y + 14, rows[r].name, -1,
                             FDK_RGB(0x80, 0x80, 0x90));
        if (rows[r].probe) {
            const fdk_font *which = fdk_font_for(font, rows[r].probe);
            const char *family = which == font ? "the default font" : family_of(which);
            fdk_canvas_draw_text(cv, label, 520, y, family, -1,
                                 FDK_RGB(0x80, 0x80, 0x90));
            printf("%-20s %s\n", rows[r].name, family);
        }
    }
    fdk_canvas_draw_text(cv, label, 16, 34 + n_rows * row_h + 6,
                         "Right: the font that draws the row's first character the default font lacks.",
                         -1, FDK_RGB(0xa0, 0xa0, 0xb0));
    fdk_font_destroy(font);
    fdk_font_destroy(label);
    fdk_window_present(win);
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        if (args.frames > 0 && !args.wait_close && --args.frames == 0)
            break;
        if (!fdk_wait_event(&ev, 16))
            continue;
        do {
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down && ev.as.key.sym == FDK_KEY_ESCAPE)
                fdk_window_request_close(win);
        } while (fdk_next_event(&ev));
    }
    if (args.dump && fdk_canvas_write_ppm(cv, args.dump) != 0)
        fprintf(stderr, "fdk: could not write %s: %s\n", args.dump, fdk_last_error());
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

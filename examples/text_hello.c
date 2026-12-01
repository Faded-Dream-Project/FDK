/*
 * text_hello — the Phase 2 "it works": real text, rendered by FDK's own
 * TrueType rasterizer, using the system's fonts (or --font).
 *
 * Draws a title, a pangram, a metrics sample row ("Hxpg baseline"), and
 * a deterministic marker block. With FDK's generated test font at
 * --size 100 the marker geometry is pixel-exact, which is what the
 * self-tests sample. Metric guide lines (ascent / baseline / descent)
 * are off by default; FDK_DEBUG_METRICS=1 draws them as 1px ticks in
 * the left margin, never over the glyphs.
 */
#include "args.h"

#define BG      FDK_RGB(0x14, 0x14, 0x20)
#define FG      FDK_RGB(0xE8, 0xE8, 0xF0)
#define ACCENT  FDK_RGB(0x53, 0xE0, 0xD3)
#define DIM     FDK_RGB(0x50, 0x50, 0x64)

static void draw(fdk_canvas *cv, fdk_font *font, fdk_font *big)
{
    fdk_canvas_clear(cv, BG);

    char line[256];
    /* line pitch = the font's own line height (ascent + descent + line
     * gap, scaled to the pixel size) — anything smaller collides */
    int lh = fdk_font_line_height(font);
    int y = 60; /* first baseline: room for the title's ascent */

    /* title in the requested size */
    snprintf(line, sizeof(line), "FDK renders text");
    fdk_canvas_draw_text(cv, font, 24, y, line, -1, FG);
    y += lh;

    /* pangram + non-ASCII (UTF-8) */
    fdk_canvas_draw_text(cv, font, 24, y,
                         "The quick brown fox jumps over the lazy dog", -1,
                         FG);
    y += lh;
    fdk_canvas_draw_text(cv, font, 24, y,
                         "UTF-8: caf\xC3\xA9 \xE2\x9C\x93 \xF0\x9F\x8E\xAE", -1,
                         ACCENT);
    y += lh;

    /* metrics sample row: H (ascender), x (x-height), p/g (descenders).
     * The guide lines are debug aids, not demo content — full-width
     * lines cut through the glyphs. With FDK_DEBUG_METRICS=1 they are
     * drawn as short 1px ticks in the left margin (x <= 18, text
     * starts at 24): same width, length and style for all three, so
     * they never touch the text in any mode. */
    int base = y;
    int asc = base - fdk_font_ascent(font);
    int desc = base + fdk_font_descent(font);
    snprintf(line, sizeof(line), "Hxpg baseline");
    fdk_canvas_draw_text(cv, font, 24, base, line, -1, FG);
    bool debug_metrics = getenv("FDK_DEBUG_METRICS") != NULL;
    if (debug_metrics) {
        fdk_canvas_draw_line(cv, 0, asc, 18, asc, DIM);
        fdk_canvas_draw_line(cv, 0, base, 18, base, DIM);
        fdk_canvas_draw_line(cv, 0, desc, 18, desc, DIM);
    }

    /* the deterministic marker block (pixel-exact with the test font) */
    if (big) {
        int m1 = 320; /* baseline of "ABC" */
        int m2 = 430; /* baseline of "AC" (kerned) */
        fdk_canvas_draw_text(cv, big, 16, m1, "ABC", -1, ACCENT);
        fdk_canvas_draw_text(cv, big, 16, m2, "AC", -1, FG);
        if (debug_metrics) {
            fdk_canvas_draw_line(cv, 0, m1, 18, m1, DIM);
            fdk_canvas_draw_line(cv, 0, m2, 18, m2, DIM);
        }
        snprintf(line, sizeof(line), "advance ABC=%d AC=%d",
                 fdk_text_width(big, "ABC", -1), fdk_text_width(big, "AC", -1));
        fdk_canvas_draw_text(cv, font, 300, m1 - 40, line, -1, DIM);
    }
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (args.font_size <= 0)
        args.font_size = 32;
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
    printf("font: %s %s at %dpx, ascent %d descent %d line %d\n%s\n",
           info.family, info.style, args.font_size, fdk_font_ascent(font),
           fdk_font_descent(font), fdk_font_line_height(font), info.path);
    /* the subpixel mode in force: the --rgba flag, FDK_TEXT_RGBA, or what
     * the platform knows of the panel (fdk_text_subpixel) */
    fdk_subpixel sp = fdk_text_subpixel();
    printf("text: %s\n", sp == FDK_SUBPIXEL_RGB ? "subpixel rgb"
           : sp == FDK_SUBPIXEL_BGR ? "subpixel bgr" : "grayscale");

    /* the marker block is pixel-exact at size 100 (units_per_em 100) */
    fdk_font *big = args.font ? fdk_font_load(args.font, 0, 100) : NULL;

    fdk_window_desc desc = {
        .width = 640,
        .height = 480,
        .title = "FDK text",
        .app_id = "org.fadeddream.fdk.text",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_font_destroy(big);
        fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }

    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        draw(fdk_window_canvas(win), font, big);
        fdk_window_present(win);
        presented++;

        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;

        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
            ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }

    if (args.dump && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_font_destroy(big);
        fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_font_destroy(big);
    fdk_font_destroy(font);
    fdk_shutdown();
    return 0;
}

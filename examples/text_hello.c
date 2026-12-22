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
 *
 * A text-quality lab on top: keys 1/2/3 switch the subpixel mode live
 * (grayscale / rgb / bgr), 4/5 step the glyph gamma — the footer shows
 * the mode in force, so an LCD panel's fringes can be compared against
 * grayscale in one run.
 */
#include "args.h"

#define BG      FDK_RGB(0x14, 0x14, 0x20)
#define FG      FDK_RGB(0xE8, 0xE8, 0xF0)
#define ACCENT  FDK_RGB(0x53, 0xE0, 0xD3)
#define DIM     FDK_RGB(0x50, 0x50, 0x64)


static fdk_subpixel g_sp = FDK_SUBPIXEL_NONE;
static int g_gamma_step = 3; /* 0..6: gamma 0.5..2.0 around the default */

static const char *sp_name(fdk_subpixel sp)
{
    return sp == FDK_SUBPIXEL_RGB ? "subpixel rgb"
           : sp == FDK_SUBPIXEL_BGR ? "subpixel bgr"
                                    : "grayscale";
}

static void draw(fdk_window *win, fdk_font *font, fdk_font *big, fdk_font *caption)
{
    fdk_canvas *cv = fdk_window_canvas(win);
    int top, height;
    fdk_window_content_rect(win, NULL, &top, NULL, &height);
    fdk_canvas_clear(cv, BG);

    char line[256];
    /* line pitch = the font's own line height (ascent + descent + line
     * gap, scaled to the pixel size) — anything smaller collides */
    int lh = fdk_font_line_height(font);
    int y = top + 60; /* first baseline: room for the title's ascent */

    /* title in the requested size */
    snprintf(line, sizeof(line), "FDK renders text");
    fdk_canvas_draw_text(cv, font, 24, y, line, -1, FG);
    y += lh;

    /* pangram + non-ASCII (UTF-8) */
    fdk_canvas_draw_text(cv, font, 24, y, "Five boxing wizards jump", -1, FG);
    y += lh;
    fdk_canvas_draw_text(cv, font, 24, y,
                         "UTF-8: caf\xC3\xA9 \xE2\x9C\x93 \xE2\x98\x85", -1,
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

    /* the lab footer: the mode in force + the keys (drawn last, below
     * every pixel the tests sample) */
    snprintf(line, sizeof(line),
             "[%s] keys: 1 grayscale · 2 rgb · 3 bgr · 4/5 gamma %.2f",
             sp_name(g_sp), 0.5 + 0.25 * g_gamma_step);
    fdk_canvas_draw_text(cv, caption ? caption : font, 24, top + height - 14, line, -1, FG);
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
        .min_width = 540, .min_height = 320,
        .title = "FDK text",
        .app_id = "org.fadeddream.fdk.text",
        .resizable = true,
        .csd = fdk_example_csd(&args),
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_font_destroy(big);
        fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }
    g_sp = fdk_text_subpixel();
    g_gamma_step = (int)((fdk_text_gamma() - 0.5) / 0.25 + 0.5);

    int presented = 0;
    fdk_event ev;
    fdk_font *caption = fdk_font_load_default(16);
    while (!fdk_window_should_close(win)) {
        draw(win, font, big, caption);
        fdk_window_present(win);
        presented++;

        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;

        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
            if (ev.as.key.sym == FDK_KEY_ESCAPE)
                break;
            /* the text-quality lab: live subpixel + gamma switches
             * (digits arrive as their codepoint, like the calculator) */
            uint32_t cp = ev.as.key.codepoint;
            if (cp == '1') {
                g_sp = FDK_SUBPIXEL_NONE;
                fdk_text_set_subpixel(g_sp);
            } else if (cp == '2') {
                g_sp = FDK_SUBPIXEL_RGB;
                fdk_text_set_subpixel(g_sp);
            } else if (cp == '3') {
                g_sp = FDK_SUBPIXEL_BGR;
                fdk_text_set_subpixel(g_sp);
            } else if (cp == '4') {
                if (g_gamma_step > 0)
                    g_gamma_step--;
                fdk_text_set_gamma(0.5 + 0.25 * g_gamma_step);
            } else if (cp == '5') {
                if (g_gamma_step < 6)
                    g_gamma_step++;
                fdk_text_set_gamma(0.5 + 0.25 * g_gamma_step);
            } else {
                goto no_report;
            }
            printf("text: %s gamma %.2f\n", sp_name(g_sp),
                   fdk_text_gamma());
            fflush(stdout);
        no_report:;
        }
    }

    if (caption) fdk_font_destroy(caption);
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

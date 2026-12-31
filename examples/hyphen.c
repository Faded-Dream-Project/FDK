/*
 * hyphen.c — hyphenation: Liang's patterns in TeX's format (or the
 * dictionary format of hunspell and libhyphen) cut the words that do
 * not fit a narrow column, and the lines close with a hyphen.
 *
 *   hyphen [PATTERN_FILE]
 *
 * Without a file a small built-in pattern set is used (enough for the
 * sample text); with one — hyph-en-us.tex of TeX Live, or the
 * hyph_en_US.dic of pyphen, hunspell or LibreOffice — the real
 * patterns of that language. The left column breaks by the Unicode
 * rules alone, the right one hyphenates; the status line tells how
 * many patterns were loaded and how many lines each column needed.
 */
#include "args.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 760
#define H 520
#define BODY 17.0
#define COLUMN 300 /* the wrap width of a column, px */

#define BG FDK_RGB(0x14, 0x14, 0x20)
#define FG FDK_RGB(0xE8, 0xE8, 0xF0)
#define DIM FDK_RGB(0x9A, 0x9A, 0xB0)
#define ACCENT FDK_RGB(0x53, 0xE0, 0xD3)

/* a small English set in TeX's format: enough for the sample text */
static const char *const builtin =
    "\\patterns{\n"
    ".hy3 hy3ph he2ph phen5a .ph4 y2p .al3t al3le .col1um .ex3pl ex3or .pa3ra pa3ra graph5y\n"
    ".de3vel de3vel3op op3ment .un1der un1der5s stand5 .ev4ery .des3erv de3serv5ing\n"
    ".land4ing .af3ter .noon .sun2 .le2t .com3fort .read3a read3a5b .wid3th\n"
    "en3ough .nex3t .line4 .with5out .ana1ly .an3a3ly .ev5er .word5 .long4 .short\n"
    "}\n";

static const char *const sample =
    "Hyphenation lets a paragraph break a long word at the right point instead of "
    "shoving the whole word to the next line, so a narrow column keeps an even right "
    "edge. Every language ships its own patterns; a toolkit only needs to read them "
    "and to apply Liang's rule: a word is wrapped in dots, every pattern that matches "
    "a part of it raises the values between its letters, and a hyphen goes wherever "
    "the value is odd. The left column breaks by the Unicode rules alone; the right "
    "one hyphenates the words that do not fit.";

static fdk_hyphenator *load_patterns(const char *path, char *note, size_t cap)
{
    if (path) {
        fdk_hyphenator *h = fdk_hyphenator_load(path);
        if (!h) {
            fprintf(stderr, "hyphen: %s\n", fdk_last_error());
            exit(1);
        }
        snprintf(note, cap, "%s", path);
        return h;
    }
    snprintf(note, cap, "the built-in set");
    return fdk_hyphenator_load_mem(builtin, strlen(builtin));
}

static fdk_paragraph *column(const char *text, fdk_font *font, fdk_hyphenator *hyph)
{
    fdk_paragraph *p = fdk_paragraph_create(text, -1);
    fdk_paragraph_set_font(p, font);
    fdk_paragraph_set_width(p, COLUMN * 64);
    fdk_paragraph_set_align(p, FDK_TEXT_ALIGN_JUSTIFY);
    fdk_paragraph_set_hyphenator(p, hyph);
    return p;
}

static void draw(fdk_window *win, fdk_font *font, fdk_font *caption, fdk_hyphenator *hyph,
                 const char *note)
{
    fdk_canvas *cv = fdk_window_canvas(win);
    int top;
    fdk_window_content_rect(win, NULL, &top, NULL, NULL);
    fdk_canvas_clear(cv, BG);
    int x_left = 24, x_right = W / 2 + 12, y = top + 12;

    char line[512];
    int patterns = 0, exceptions = 0;
    fdk_hyphenator_stats(hyph, &patterns, &exceptions);
    int left = 0, right = 0;
    fdk_hyphenator_minima(hyph, &left, &right);

    fdk_paragraph *plain = column(sample, font, NULL);
    fdk_paragraph *hyphenated = column(sample, font, hyph);

    snprintf(line, sizeof line, "without hyphenation: %d lines",
             fdk_paragraph_line_count(plain));
    fdk_canvas_draw_text(cv, caption, x_left, y, line, -1, DIM);
    snprintf(line, sizeof line, "with hyphenation: %d lines",
             fdk_paragraph_line_count(hyphenated));
    fdk_canvas_draw_text(cv, caption, x_right, y, line, -1, ACCENT);
    y += 8;
    fdk_canvas_draw_paragraph(cv, plain, x_left * 64, y * 64);
    fdk_canvas_draw_paragraph(cv, hyphenated, x_right * 64, y * 64);
    int lines = fdk_paragraph_line_count(plain) > fdk_paragraph_line_count(hyphenated)
                    ? fdk_paragraph_line_count(plain)
                    : fdk_paragraph_line_count(hyphenated);
    y += lines * fdk_font_line_height(font) + 10;

    snprintf(line, sizeof line, "%d patterns, %d exceptions from %s; at least %d letters "
             "before and %d after a hyphen",
             patterns, exceptions, note, left, right);
    fdk_canvas_draw_text(cv, caption, x_left, y, line, -1, DIM);
    fdk_paragraph_destroy(plain);
    fdk_paragraph_destroy(hyphenated);
}

int main(int argc, char **argv)
{
    /* the pattern file is this example's own argument */
    const char *file = NULL;
    int n = 1;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-' && !file && !fdk_example_takes_value(argv[i - 1]))
            file = argv[i];
        else
            argv[n++] = argv[i];
    }
    argv[n] = NULL;
    argc = n;

    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (args.font_size <= 0)
        args.font_size = (int)BODY;
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_font *font = args.font ? fdk_font_load(args.font, 0, args.font_size)
                               : fdk_font_load_default(args.font_size);
    fdk_font *caption = fdk_font_load_default(15);
    if (!font || !caption) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    char note[256];
    fdk_hyphenator *hyph = load_patterns(file, note, sizeof note);
    if (!hyph) {
        fprintf(stderr, "hyphen: %s\n", fdk_last_error());
        return 1;
    }

    fdk_window_desc desc = {
        .width = W,
        .height = H,
        .min_width = W,
        .min_height = H,
        .title = "FDK hyphenation",
        .app_id = "org.fadeddream.fdk.hyphen",
        .resizable = false,
        .csd = fdk_example_csd(&args),
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        draw(win, font, caption, hyph, note);
        fdk_window_present(win);
        presented++;
        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;
        if (!fdk_wait_event(&ev, args.frames > 0 && !args.wait_close ? 16 : -1))
            continue;
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down && ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }
    int failed = 0;
    if (args.dump && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        failed = 1;
    }
    fdk_window_destroy(win);
    fdk_hyphenator_destroy(hyph);
    fdk_font_destroy(caption);
    fdk_font_destroy(font);
    fdk_shutdown();
    return failed;
}

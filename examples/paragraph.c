/*
 * paragraph.c — rich paragraphs: text laid out at a wrap width with a
 * style over every run, justified and aligned, with tab stops,
 * elision, right-to-left text and vertical writing. The paragraph at
 * the top left is editable geometry without an editor: click to put
 * the caret, drag to select, move with the arrow keys (Shift extends
 * the selection); the status line reports where the caret is.
 *
 *   --frames N     draw N frames and exit        --dump FILE.ppm
 */
#include <fdk/fdk.h>

#include "args.h"

#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>

#define W 860
#define H 560
#define BODY 17.0

/* the interactive paragraph */
static const char story[] = "The quick brown fox jumps over the lazy dog. "
                            "Every good jump deserves a landing, and every landing "
                            "deserves a nap in the afternoon sun.";
/* a right-to-left paragraph: Arabic, a number, Latin, Hebrew */
static const char mixed[] = "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 \xd8\xa8\xd8\xa7\xd9\x84\xd8\xb9\xd8\xa7\xd9\x84\xd9\x85"
                            " Hello 123 world \xe2\x80\x94 \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d \xd7\xa2\xd7\x95\xd7\x9c\xd7\x9d.";
static const char priced[] = "Widget\t12.50\nGadget\t3.00\n"
                             "Thing with a long name\t145.00\nGift\t0.99";
static const char long_line[] = "A line that goes on and on until the width runs out "
                                "and the ellipsis takes over from the text.";
static const char vertical_text[] = "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe3\x81\xae\xe7\xb8\xa6\xe6\x9b\xb8\xe3\x81\x8d"
                                    " Latin \xe3\x81\xa7\xe3\x81\x99\xe3\x80\x82\xe4\xb8\xad\xe6\x96\x87\xe3\x82\x82"
                                    "\xe3\x81\x82\xe3\x82\x8a\xe3\x81\xbe\xe3\x81\x99\xe3\x80\x82";

typedef struct {
    fdk_paragraph *p;
    int x, y; /* where it is drawn, px */
} placed;

static fdk_paragraph *story_p, *mixed_p, *priced_p, *elided_p, *vertical_p;
static fdk_font *body, *bold;
static int caret, anchor; /* byte offsets; anchor is where a selection started */
static fdk_caret_affinity affinity;
static bool dragging;
static int vertical_cjk; /* 1: a CJK font draws the vertical column */

/* a bold face of the default font's family, through the system's fonts
 * (all of them: the enumeration's own count, no fixed cap) */
static fdk_font *load_bold(const fdk_font *regular)
{
    fdk_font_info info;
    fdk_font_get_info(regular, &info);
    int n;
    fdk_font_info *infos = fdk_example_fonts(&n);
    fdk_font *bold = NULL;
    for (int i = 0; i < n && !bold; i++)
        if (!strcmp(infos[i].family, info.family) && infos[i].weight >= 600 &&
            !infos[i].italic_face)
            bold = fdk_font_load_px(infos[i].path, 0, BODY);
    free(infos);
    return bold;
}

/* does the font cover the CJK ideographs and Latin, by its own glyphs
 * (no system fallback: the question is about this font) */
static bool covers_cjk(const fdk_font_info *info, fdk_font **out)
{
    fdk_font *f = fdk_font_load_px(info->path, 0, BODY);
    if (!f)
        return false;
    fdk_font_set_system_fallback(f, false);
    if (fdk_font_covers(f, 0x65E5) && fdk_font_covers(f, 'L')) {
        *out = f;
        return true;
    }
    fdk_font_destroy(f);
    return false;
}

/* a family name that says the font is for CJK (the families that are
 * not are not loaded at all: with thousands of fonts installed that
 * is the difference between a blink and seconds) */
static bool cjk_family(const char *family)
{
    static const char *const names[] = { "CJK", "Han", "Hei", "Song", "Ming", "Kai", "Gothic",
                                         "Mincho", "WenQuanYi", "Droid Sans Fallback",
                                         "Unifont", "AR PL", NULL };
    for (int i = 0; names[i]; i++) {
        /* a case-insensitive substring test (ASCII family names) */
        size_t nl = strlen(names[i]);
        for (const char *p = family; *p; p++) {
            size_t k = 0;
            while (k < nl && p[k] && toupper((unsigned char)p[k]) == names[i][k])
                k++;
            if (k == nl)
                return true;
        }
    }
    return false;
}

/* the first installed font that covers the CJK ideographs and Latin:
 * the families named for CJK first, then every font (a .ttc's first
 * face is used) */
static fdk_font *load_cjk(void)
{
    int n;
    fdk_font_info *infos = fdk_example_fonts(&n);
    fdk_font *cjk = NULL;
    for (int i = 0; i < n && !cjk; i++)
        if (cjk_family(infos[i].family))
            covers_cjk(&infos[i], &cjk);
    for (int i = 0; i < n && !cjk; i++)
        if (!cjk_family(infos[i].family))
            covers_cjk(&infos[i], &cjk);
    free(infos);
    return cjk;
}

static void draw_caret(fdk_canvas *cv, const placed *pl, fdk_color color)
{
    fdk_rect_266 r;
    if (!fdk_paragraph_caret_rect(pl->p, caret, affinity, &r))
        return;
    int x = pl->x + r.x / 64, y = pl->y + r.y / 64;
    fdk_canvas_fill_rect(cv, x, y, 2, (r.h + 63) / 64, color);
}

static void draw_selection(fdk_canvas *cv, const placed *pl, int a, int b, fdk_color color)
{
    if (a == b)
        return;
    fdk_rect_266 boxes[16];
    int n = fdk_paragraph_selection_rects(pl->p, a, b, boxes, 16);
    for (int i = 0; i < n && i < 16; i++)
        fdk_canvas_fill_rect(cv, pl->x + boxes[i].x / 64, pl->y + boxes[i].y / 64,
                             (boxes[i].w + 63) / 64, (boxes[i].h + 63) / 64, color);
}

static void draw_paragraph(fdk_canvas *cv, const placed *pl)
{
    fdk_canvas_draw_paragraph(cv, pl->p, pl->x * 64, pl->y * 64);
}

static void redraw(fdk_canvas *cv, fdk_font *label)
{
    fdk_canvas_clear(cv, FDK_RGB(0x1c, 0x1c, 0x24));
    fdk_color dim = FDK_RGB(0x80, 0x80, 0x90);
    fdk_color sel = FDK_RGBA(0x50, 0x80, 0xe0, 0x80);

    /* the interactive paragraph: selection first, then the text, then the caret */
    placed st = { story_p, 24, 74 };
    int a = anchor < caret ? anchor : caret, b = anchor < caret ? caret : anchor;
    draw_selection(cv, &st, a, b, sel);
    draw_paragraph(cv, &st);
    draw_caret(cv, &st, FDK_RGB(0xff, 0xff, 0xff));
    fdk_line_info li;
    char status[160];
    if (fdk_paragraph_caret_line(st.p, caret) >= 0 && fdk_paragraph_line(st.p, fdk_paragraph_caret_line(st.p, caret), &li))
        snprintf(status, sizeof status, "caret %d  line %d  (%d..%d)  %s  [%d, %d) selected",
                 caret, fdk_paragraph_caret_line(st.p, caret) + 1, li.start, li.end,
                 affinity == FDK_AFFINITY_AFTER ? "after" : "before", a, b);
    else
        snprintf(status, sizeof status, "caret %d", caret);
    fdk_canvas_draw_text(cv, label, 24, 32, "Justified with styles: click, drag, arrows, Shift+arrows", -1, dim);
    fdk_canvas_draw_text(cv, label, 24, 32 + 17, status, -1, FDK_RGB(0xa0, 0xd0, 0xff));
    printf("rect story %d %d %d %d\n", st.x, st.y, fdk_paragraph_width_266(st.p) / 64,
           fdk_paragraph_height_266(st.p) / 64);

    /* right-to-left: the base direction comes from the text; a range is selected */
    placed mx = { mixed_p, 450, 74 };
    draw_selection(cv, &mx, 0, 20, sel);
    draw_paragraph(cv, &mx);
    fdk_canvas_draw_text(cv, label, mx.x, 32, "Right-to-left base, numbers, Hebrew", -1, dim);
    printf("rect mixed %d %d %d %d\n", mx.x, mx.y, fdk_paragraph_width_266(mx.p) / 64,
           fdk_paragraph_height_266(mx.p) / 64);

    /* tab stops: the prices end at one place */
    placed pr = { priced_p, 24, 300 };
    draw_paragraph(cv, &pr);
    fdk_canvas_draw_text(cv, label, 24, 280, "Tab stops (right at 240 px, center at 120 px)", -1, dim);

    /* elision */
    placed el = { elided_p, 450, 300 };
    draw_paragraph(cv, &el);
    fdk_canvas_draw_text(cv, label, 450, 280, "One line, the rest elided", -1, dim);

    /* vertical writing: columns from the right */
    placed vt = { vertical_p, 24, 420 };
    draw_paragraph(cv, &vt);
    fdk_canvas_draw_text(cv, label, 24, 400,
                         vertical_cjk ? "Vertical writing (upright kana and ideographs, rotated Latin)"
                                      : "Vertical writing (no CJK font installed: all rotated)",
                         -1, dim);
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
        .title = "FDK paragraphs",
        .width = W,
        .height = H,
        .app_id = "org.fadeddream.fdk.paragraph",
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    body = fdk_font_load_default_px(BODY);
    bold = load_bold(body);
    fdk_font *cjk = NULL;
    fdk_font *label = fdk_font_load_default_px(12);

    story_p = fdk_paragraph_create(story, -1);
    fdk_paragraph_set_font(story_p, body);
    fdk_paragraph_set_width(story_p, 400 * 64);
    fdk_paragraph_set_align(story_p, FDK_TEXT_ALIGN_JUSTIFY);
    fdk_paragraph_set_line_height(story_p, 26 * 64);
    /* the styles over the first sentence's words */
    const char *w = strstr(story, "quick");
    fdk_run_style s = { (int)(w - story), (int)(w - story + 5), bold, FDK_RGB(0xff, 0x60, 0x60), 0,
                        true, false, 0 };
    fdk_paragraph_add_style(story_p, &s);
    w = strstr(story, "fox");
    s.start = (int)(w - story), s.end = s.start + 3, s.font = NULL,
    s.foreground = FDK_RGB(0xf0, 0xf0, 0xf0), s.underline = false, s.strike = true;
    fdk_paragraph_add_style(story_p, &s);
    w = strstr(story, "jumps");
    s.start = (int)(w - story), s.end = s.start + 5, s.strike = false, s.rise = 3 * 64,
    s.background = FDK_RGB(0x30, 0x50, 0x30);
    fdk_paragraph_add_style(story_p, &s);
    w = strstr(story, "lazy dog");
    s.start = (int)(w - story), s.end = s.start + 8, s.rise = 0, s.background = 0,
    s.foreground = FDK_RGB(0x60, 0xc0, 0xff);
    fdk_paragraph_add_style(story_p, &s);

    mixed_p = fdk_paragraph_create(mixed, -1);
    fdk_paragraph_set_font(mixed_p, body);
    fdk_paragraph_set_width(mixed_p, 380 * 64);

    priced_p = fdk_paragraph_create(priced, -1);
    fdk_paragraph_set_font(priced_p, body);
    fdk_paragraph_add_tab_stop(priced_p, 240 * 64, FDK_TAB_RIGHT);
    fdk_paragraph_add_tab_stop(priced_p, 120 * 64, FDK_TAB_CENTER);

    elided_p = fdk_paragraph_create(long_line, -1);
    fdk_paragraph_set_font(elided_p, body);
    fdk_paragraph_set_width(elided_p, 380 * 64);
    fdk_paragraph_set_max_lines(elided_p, 1);

    vertical_p = fdk_paragraph_create(vertical_text, -1);
    cjk = load_cjk();
    vertical_cjk = cjk != NULL;
    fdk_paragraph_set_font(vertical_p, cjk ? cjk : body);
    fdk_paragraph_set_vertical(vertical_p, true);
    fdk_paragraph_set_width(vertical_p, 130 * 64);

    caret = 4;
    affinity = FDK_AFFINITY_AFTER;
    anchor = caret;

    fdk_canvas *cv = fdk_window_canvas(win);
    redraw(cv, label);
    fdk_window_present(win);
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        if (args.frames > 0 && !args.wait_close && --args.frames == 0)
            break;
        if (!fdk_wait_event(&ev, 16))
            continue;
        bool changed = false;
        do {
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down && ev.as.key.sym != FDK_KEY_NONE) {
                fdk_caret_move move = FDK_MOVE_START;
                bool moves = true;
                switch (ev.as.key.sym) {
                case FDK_KEY_LEFT:
                    move = (ev.as.key.mods & FDK_MOD_CTRL) ? FDK_MOVE_WORD_LEFT : FDK_MOVE_LEFT;
                    break;
                case FDK_KEY_RIGHT:
                    move = (ev.as.key.mods & FDK_MOD_CTRL) ? FDK_MOVE_WORD_RIGHT : FDK_MOVE_RIGHT;
                    break;
                case FDK_KEY_UP:
                    move = FDK_MOVE_UP;
                    break;
                case FDK_KEY_DOWN:
                    move = FDK_MOVE_DOWN;
                    break;
                case FDK_KEY_HOME:
                    move = FDK_MOVE_LINE_START;
                    break;
                case FDK_KEY_END:
                    move = FDK_MOVE_LINE_END;
                    break;
                default:
                    moves = false;
                }
                if (ev.as.key.sym == FDK_KEY_ESCAPE)
                    fdk_window_request_close(win);
                else if (moves) {
                    int next = fdk_paragraph_move_caret(story_p, caret, affinity, move, &affinity);
                    if (next >= 0) {
                        if (!(ev.as.key.mods & FDK_MOD_SHIFT))
                            anchor = next;
                        else if (anchor < 0)
                            anchor = caret;
                        caret = next;
                        changed = true;
                    }
                }
            } else if (ev.type == FDK_EVENT_POINTER_BUTTON && ev.as.button.button == 1) {
                placed st = { story_p, 24, 74 };
                int x = (ev.as.button.x - st.x) * 64, y = (ev.as.button.y - st.y) * 64;
                int hit = fdk_paragraph_hit_test(story_p, x, y, &affinity);
                if (hit >= 0) {
                    if (ev.as.button.down) {
                        dragging = true;
                        anchor = caret = hit;
                    } else if (dragging) {
                        dragging = false;
                        caret = hit;
                    }
                    changed = true;
                }
            } else if (ev.type == FDK_EVENT_POINTER_MOTION && dragging) {
                placed st = { story_p, 24, 74 };
                int hit = fdk_paragraph_hit_test(story_p, (ev.as.motion.x - st.x) * 64,
                                                 (ev.as.motion.y - st.y) * 64, &affinity);
                if (hit >= 0 && hit != caret) {
                    caret = hit;
                    changed = true;
                }
            }
        } while (fdk_next_event(&ev));
        if (changed) {
            redraw(cv, label);
            fdk_window_present(win);
        }
    }
    if (args.dump && fdk_canvas_write_ppm(cv, args.dump) != 0)
        fprintf(stderr, "fdk: could not write %s: %s\n", args.dump, fdk_last_error());
    fdk_paragraph_destroy(story_p);
    fdk_paragraph_destroy(mixed_p);
    fdk_paragraph_destroy(priced_p);
    fdk_paragraph_destroy(elided_p);
    fdk_paragraph_destroy(vertical_p);
    if (cjk)
        fdk_font_destroy(cjk);
    fdk_font_destroy(bold);
    fdk_font_destroy(body);
    fdk_font_destroy(label);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

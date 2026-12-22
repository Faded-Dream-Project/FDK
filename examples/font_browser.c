/*
 * font_browser — enumerate the system fonts and draw the list.
 *
 * Exercises FDK's built-in font discovery (no fontconfig): standard font
 * directories, XDG data dirs and the FDK_FONT_PATH override, recursive
 * scan, name-table parsing for family and style, OS/2 weight/italic.
 * The list is deduplicated (symlinked files and repeated family/style
 * pairs collapse), sorted by family then style, grouped by family, and
 * drawn in fixed columns with measured truncation. Up/Down/PgUp/PgDn/
 * Home/End scroll. Prints the list to stdout too, so the self-test can
 * count what the machine has.
 */
#include "args.h"

#define BG     FDK_RGB(0x12, 0x12, 0x1A)
#define FG     FDK_RGB(0xE8, 0xE8, 0xF0)
#define ACCENT FDK_RGB(0x53, 0xE0, 0xD3)
#define DIM    FDK_RGB(0x50, 0x50, 0x64)

#define MAX_LIST 4096

/* column layout (window is 900 wide) */
#define COL_FAMILY_X 20
#define COL_FAMILY_W 250
#define COL_STYLE_X  276
#define COL_STYLE_W  170
#define COL_PATH_X   456

typedef struct {
    const fdk_font_info *info;
    bool first_of_family; /* draw the family name only on group starts */
} row_t;

static fdk_font_info *infos;
static row_t rows[MAX_LIST];
static int n_rows;

/* draw s at (x, y) clipped to wmax pixels, "..." if it does not fit */
static void draw_clipped(fdk_canvas *cv, fdk_font *font, int x, int y,
                         int wmax, const char *s, fdk_color col)
{
    if (wmax <= 0)
        return;
    int cx, cy, cw, ch;
    fdk_canvas_get_clip(cv, &cx, &cy, &cw, &ch);
    fdk_canvas_set_clip(cv, x, cy, wmax, ch);
    if (fdk_text_width(font, s, -1) <= wmax) {
        fdk_canvas_draw_text(cv, font, x, y, s, -1, col);
        fdk_canvas_set_clip(cv, cx, cy, cw, ch);
        return;
    }
    static const char dots[] = "...";
    int dw = fdk_text_width(font, dots, -1);
    int len = (int)strlen(s);
    int k = len;
    /* shrink to a UTF-8 boundary that fits together with the dots; the
     * canvas clip also bounds glyph overhang and rounding */
    int budget = wmax - dw;
    while (k > 0) {
        while (k > 0 && (s[k] & 0xC0) == 0x80)
            k--; /* skip continuation bytes: land on a boundary */
        if (fdk_text_width(font, s, k) <= budget)
            break;
        k--;
    }
    int w = fdk_canvas_draw_text(cv, font, x, y, s, k, col);
    fdk_canvas_draw_text(cv, font, x + w, y, dots, -1, col);
    fdk_canvas_set_clip(cv, cx, cy, cw, ch);
}

static int cmp_info(const void *a, const void *b)
{
    const fdk_font_info *x = a, *y = b;
    int r = strcasecmp(x->family, y->family);
    if (r != 0)
        return r;
    return strcasecmp(x->style, y->style);
}

/* sorted, deduplicated display list built from the enumeration */
static void build_rows(int n)
{
    qsort(infos, (size_t)n, sizeof(*infos), cmp_info);
    n_rows = 0;
    for (int i = 0; i < n && n_rows < MAX_LIST; i++) {
        if (i > 0 && strcasecmp(infos[i].family, infos[i - 1].family) == 0 &&
            strcasecmp(infos[i].style, infos[i - 1].style) == 0)
            continue; /* same face again (variable + static copy, ...) */
        rows[n_rows].info = &infos[i];
        rows[n_rows].first_of_family =
            i == 0 || strcasecmp(infos[i].family, infos[i - 1].family) != 0;
        n_rows++;
    }
}

static int draw(fdk_window *win, fdk_font *font, int total_files, int scroll)
{
    fdk_canvas *cv = fdk_window_canvas(win);
    int inset;
    fdk_window_content_rect(win, NULL, &inset, NULL, NULL);
    int header = 40 + inset;
    int w = fdk_canvas_width(cv);
    int h = fdk_canvas_height(cv);
    fdk_canvas_clear(cv, BG);
    char line[128];

    int lh = fdk_font_line_height(font);
    if (lh < 4)
        lh = 18;

    snprintf(line, sizeof(line),
             "fonts: %d files, %d faces",
             total_files, n_rows);
    draw_clipped(cv, font, COL_FAMILY_X, header, COL_FAMILY_W, line,
                 ACCENT);
    draw_clipped(cv, font, COL_PATH_X, header, w - COL_PATH_X - 16,
                 "Up/Down/PgUp/PgDn scroll", ACCENT);

    int top = header + 2 * lh;
    int visible = (h - top - lh - 8) / lh;
    if (visible < 1)
        visible = 1;
    if (scroll > n_rows - visible)
        scroll = n_rows - visible;
    if (scroll < 0)
        scroll = 0;

    int y = top;
    for (int i = scroll; i < n_rows && i < scroll + visible; i++) {
        if (rows[i].first_of_family)
            draw_clipped(cv, font, COL_FAMILY_X, y, COL_FAMILY_W,
                         rows[i].info->family, FG);
        draw_clipped(cv, font, COL_STYLE_X, y, COL_STYLE_W,
                     rows[i].info->style, DIM);
        draw_clipped(cv, font, COL_PATH_X, y, w - COL_PATH_X - 16,
                     rows[i].info->path, DIM);
        y += lh;
    }

    snprintf(line, sizeof(line), "Esc quits");
    draw_clipped(cv, font, COL_FAMILY_X, h - 12, COL_FAMILY_W,
                 line, DIM);
    return scroll;
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (args.font_size <= 0)
        args.font_size = 16; /* dense rows: font lists are long */

    infos = malloc((size_t)MAX_LIST * sizeof(*infos));
    if (!infos) {
        fprintf(stderr, "fdk: out of memory\n");
        return 1;
    }
    int total = fdk_font_enumerate(infos, MAX_LIST);
    if (total > MAX_LIST)
        total = MAX_LIST;
    build_rows(total);
    printf("fonts: %d files, %d faces\n", total, n_rows);
    printf("columns: %d %d %d\n",
           COL_FAMILY_X + COL_FAMILY_W + 2,
           COL_STYLE_X + COL_STYLE_W + 4,
           COL_STYLE_X + COL_STYLE_W + 6);
    for (int i = 0; i < n_rows; i++)
        printf("  %s | %s | %s\n", rows[i].info->family, rows[i].info->style,
               rows[i].info->path);

    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        free(infos);
        return 1;
    }
    fdk_font *font = args.font ? fdk_font_load(args.font, 0, args.font_size)
                               : fdk_font_load_default(args.font_size);
    if (!font) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        free(infos);
        return 1;
    }
    fdk_font_info info;
    fdk_font_get_info(font, &info);
    printf("default font: %s %s (%s)\n", info.family, info.style, info.path);

    fdk_window_desc desc = {
        .width = 900,
        .height = 640,
        .min_width = 600, .min_height = 200,
        .title = "FDK font browser",
        .app_id = "org.fadeddream.fdk.fonts",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_font_destroy(font);
        fdk_shutdown();
        free(infos);
        return 1;
    }

    int scroll = 0;
    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        scroll = draw(win, font, total, scroll);
        fdk_window_present(win);
        presented++;

        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;

        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        if (ev.type == FDK_EVENT_POINTER_WHEEL)
            scroll -= ev.as.wheel.dy * 3;
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
            int page = 20;
            switch (ev.as.key.sym) {
            case FDK_KEY_ESCAPE:
                goto done;
            case FDK_KEY_UP:
                scroll--;
                break;
            case FDK_KEY_DOWN:
                scroll++;
                break;
            case FDK_KEY_PAGE_UP:
                scroll -= page;
                break;
            case FDK_KEY_PAGE_DOWN:
                scroll += page;
                break;
            case FDK_KEY_HOME:
                scroll = 0;
                break;
            case FDK_KEY_END:
                scroll = n_rows;
                break;
            default:
                break;
            }
            if (scroll < 0)
                scroll = 0;
            if (scroll > n_rows - 1)
                scroll = n_rows - 1;
        }
    }
done:

    if (args.dump && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_font_destroy(font);
        fdk_shutdown();
        free(infos);
        return 1;
    }
    fdk_window_destroy(win);
    fdk_font_destroy(font);
    fdk_shutdown();
    free(infos);
    return 0;
}

/*
 * cursor_demo — the Phase 2 cursor-shapes example: cursor shapes from
 * the system cursor themes (XCURSOR_THEME / XCURSOR_SIZE honored, no
 * bundled cursors — the same policy as fonts).
 *
 * The window is a 3x4 grid of zones, one per FDK_CURSOR_*: moving the
 * pointer over a zone sets the window cursor to that shape via
 * fdk_window_set_cursor(). Prints one line per shape change, so the
 * self-test can verify the API path end to end even where the server
 * cursor itself is not observable.
 */
#include "args.h"

#define BG     FDK_RGB(0x12, 0x12, 0x1A)
#define FG     FDK_RGB(0xE8, 0xE8, 0xF0)
#define ACCENT FDK_RGB(0x53, 0xE0, 0xD3)
#define DIM    FDK_RGB(0x50, 0x50, 0x64)

typedef struct {
    const char *label;
    fdk_cursor cursor;
} zone;
static const zone zones[] = {
    { "default", FDK_CURSOR_DEFAULT },
    { "none", FDK_CURSOR_NONE },
    { "text", FDK_CURSOR_TEXT },
    { "pointer", FDK_CURSOR_POINTER },
    { "crosshair", FDK_CURSOR_CROSSHAIR },
    { "wait", FDK_CURSOR_WAIT },
    { "move", FDK_CURSOR_MOVE },
    { "resize ns", FDK_CURSOR_RESIZE_NS },
    { "resize ew", FDK_CURSOR_RESIZE_EW },
    { "resize nwse", FDK_CURSOR_RESIZE_NWSE },
    { "resize nesw", FDK_CURSOR_RESIZE_NESW },
    { "not allowed", FDK_CURSOR_NOT_ALLOWED },
};
#define NZONES ((int)(sizeof(zones) / sizeof(zones[0])))
#define COLS 3

static fdk_font *font;
static int hover = -1;

static void draw(fdk_canvas *cv, int w, int h)
{
    fdk_canvas_clear(cv, BG);
    int cw = w / COLS, ch = h / ((NZONES + COLS - 1) / COLS);
    for (int i = 0; i < NZONES; i++) {
        int x = (i % COLS) * cw, y = (i / COLS) * ch;
        fdk_color border = i == hover ? ACCENT : DIM;
        fdk_canvas_draw_rect(cv, x + 4, y + 4, cw - 8, ch - 8, border);
        int ty = y + ch / 2 + 5;
        fdk_canvas_draw_text(cv, font, x + 16, ty, zones[i].label, -1,
                             i == hover ? ACCENT : FG);
    }
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (args.font_size <= 0)
        args.font_size = 16;

    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    font = args.font ? fdk_font_load(args.font, 0, args.font_size)
                     : fdk_font_load_default(args.font_size);
    if (!font) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }

    fdk_window_desc desc = {
        .width = 640,
        .height = 480,
        .title = "FDK cursors",
        .app_id = "org.fadeddream.fdk.cursors",
        .resizable = false,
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
        int w, h;
        fdk_window_get_size(win, &w, &h);
        draw(fdk_window_canvas(win), w, h);
        fdk_window_present(win);
        presented++;

        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;

        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        if (ev.type == FDK_EVENT_POINTER_MOTION) {
            int cw = w / COLS, ch = h / ((NZONES + COLS - 1) / COLS);
            int col = ev.as.motion.x / cw, row = ev.as.motion.y / ch;
            int z = row * COLS + col;
            if (z >= 0 && z < NZONES && z != hover) {
                hover = z;
                if (fdk_window_set_cursor(win, zones[z].cursor) == 0)
                    printf("cursor: %s\n",
                           zones[z].label); /* live: flushed below */
                fflush(stdout);
            }
        } else if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
                   ev.as.key.sym == FDK_KEY_ESCAPE) {
            break;
        }
    }

    if (args.dump && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_font_destroy(font);
    fdk_shutdown();
    return 0;
}

/*
 * font_browser — enumerate the system fonts and draw the list.
 *
 * Exercises FDK's built-in font discovery (no fontconfig): standard font
 * directories, XDG data dirs and the FDK_FONT_PATH override, recursive
 * scan, name-table parsing for family and style. Prints the list to
 * stdout too, so the self-test can count what the machine has.
 */
#include "args.h"

#define BG     FDK_RGB(0x12, 0x12, 0x1A)
#define FG     FDK_RGB(0xE8, 0xE8, 0xF0)
#define ACCENT FDK_RGB(0x53, 0xE0, 0xD3)
#define DIM    FDK_RGB(0x50, 0x50, 0x64)

#define MAX_LIST 256

static fdk_font_info infos[MAX_LIST];

static void draw(fdk_canvas *cv, fdk_font *font, int total, int rows)
{
    int w = fdk_canvas_width(cv);
    fdk_canvas_clear(cv, BG);
    char line[512]; // holds a full font path (info->path is 512)

    snprintf(line, sizeof(line), "system fonts found: %d (showing %d)",
             total, rows);
    fdk_canvas_draw_text(cv, font, 20, 40, line, -1, ACCENT);

    int lh = fdk_font_line_height(font);
    if (lh < 4)
        lh = 18;
    int y = 40 + 2 * lh;
    for (int i = 0; i < rows; i++) {
        /* draw straight from the info structs: no copies, no truncation */
        int nx = fdk_canvas_draw_text(cv, font, 20, y, infos[i].family, -1,
                                      FG);
        fdk_canvas_draw_text(cv, font, nx + 8, y, infos[i].style, -1, DIM);
        fdk_canvas_draw_text(cv, font, 360, y, infos[i].path, -1, DIM);
        y += lh;
        if (y > fdk_canvas_height(cv) - 10)
            break;
    }
    (void)w;
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;

    int total = fdk_font_enumerate(infos, MAX_LIST);
    printf("fonts: %d\n", total);
    for (int i = 0; i < total && i < 32; i++)
        printf("  %s | %s | %s\n", infos[i].family, infos[i].style,
               infos[i].path);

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
    if (font) {
        fdk_font_info info;
        fdk_font_get_info(font, &info);
        printf("default font: %s %s (%s)\n", info.family, info.style,
               info.path);
    }

    fdk_window_desc desc = {
        .width = 900,
        .height = 640,
        .title = "FDK font browser",
        .app_id = "org.fadeddream.fdk.fonts",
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
        draw(fdk_window_canvas(win), font, total,
             total < MAX_LIST ? total : MAX_LIST);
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
        fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_font_destroy(font);
    fdk_shutdown();
    return 0;
}

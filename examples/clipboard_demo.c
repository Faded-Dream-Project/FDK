/*
 * clipboard_demo — copy, paste, prove it.
 *
 * Sets "FDK clipboard!" as the selection, then reads the current
 * selection back and shows it. Under the Xvfb self-test the read
 * round-trips through the X server (we own the selection, so the server
 * asks us for the text and hands it back); under the Wayland mock
 * compositor the mock takes over the selection with its own text after
 * verifying ours, so both directions are exercised.
 */
#include "args.h"

#define BG     FDK_RGB(0x12, 0x12, 0x1A)
#define FG     FDK_RGB(0xE8, 0xE8, 0xF0)
#define ACCENT FDK_RGB(0x53, 0xE0, 0xD3)
#define DIM    FDK_RGB(0x50, 0x50, 0x64)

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

    const char *SET_TEXT = "FDK clipboard!";
    char got[FDK_CLIPBOARD_MAX];

    printf("backend: %s\n", fdk_backend_name());
    fflush(stdout);

    int rc = fdk_clipboard_set_text(SET_TEXT);
    printf("set: %s (%s)\n", rc == 0 ? SET_TEXT : "(failed)",
           rc == 0 ? "ok" : fdk_last_error());
    fflush(stdout);

    int n = fdk_clipboard_get_text(got, sizeof(got), 2000);
    printf("got: %.*s\n", n, got);
    fflush(stdout);

    fdk_font *font = args.font ? fdk_font_load(args.font, 0, args.font_size)
                               : fdk_font_load_default(args.font_size);

    fdk_window_desc desc = {
        .width = 480,
        .height = 200,
        .title = "FDK clipboard",
        .app_id = "org.fadeddream.fdk.clipboard",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        if (font)
            fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }

    fdk_event ev;
    int presented = 0;
    while (!fdk_window_should_close(win)) {
        fdk_canvas *cv = fdk_window_canvas(win);
        fdk_canvas_clear(cv, BG);
        if (font) {
            fdk_canvas_draw_text(cv, font, 20, 50, "copied:", -1, DIM);
            fdk_canvas_draw_text(cv, font, 20, 80, SET_TEXT, -1, FG);
            fdk_canvas_draw_text(cv, font, 20, 120, "pasted:", -1, DIM);
            fdk_canvas_draw_text(cv, font, 20, 150, got, -1, ACCENT);
        }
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

    if (args.dump &&
        fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
            if (font)
            fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    if (font)
        fdk_font_destroy(font);
    fdk_shutdown();
    return 0;
}

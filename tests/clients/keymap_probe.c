/*
 * keymap_probe — watch the keyboard pipeline at work.
 *
 * Prints every key event with its resolved keysym, codepoint and the
 * backend in use. On Wayland the keysyms come from FDK's built-in XKB
 * keymap compiler (the keymap text the compositor delivers), so this is
 * the example that shows real layouts, Shift and Caps Lock working. The
 * self-test drives it through the mock compositor, which sends a keymap
 * and a scripted sequence of keys.
 */
#include "args.h"

#define BG     FDK_RGB(0x12, 0x12, 0x1A)
#define FG     FDK_RGB(0xE8, 0xE8, 0xF0)
#define ACCENT FDK_RGB(0x53, 0xE0, 0xD3)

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
    printf("backend: %s\n", fdk_backend_name());
    fflush(stdout);

    fdk_window_desc desc = {
        .width = 480,
        .height = 240,
        .title = "FDK keymap",
        .app_id = "org.fadeddream.fdk.keymap",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }

    char typed[128];
    int typed_n = 0;
    typed[0] = '\0';

    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        fdk_canvas *cv = fdk_window_canvas(win);
        fdk_canvas_clear(cv, BG);
        if (font) {
            fdk_canvas_draw_text(cv, font, 20, 60, "type something...", -1,
                                FG);
            fdk_canvas_draw_text(cv, font, 20, 140, typed, -1, ACCENT);
        }
        fdk_window_present(win);

        if (!fdk_wait_event(&ev, -1))
            break;

        if (ev.type == FDK_EVENT_KEY) {
            fprintf(stderr, "mods=%u repeat=%d\n", ev.as.key.mods, ev.as.key.repeat);
            printf("key sym=0x%x codepoint=%u down=%d\n", ev.as.key.sym,
                   ev.as.key.codepoint, ev.as.key.down);
            fflush(stdout);
            if (ev.as.key.down && ev.as.key.codepoint >= 32 &&
                ev.as.key.codepoint < 127 && typed_n < 100)
                typed[typed_n++] = (char)ev.as.key.codepoint,
                    typed[typed_n] = '\0';
        } else if (ev.type == FDK_EVENT_WINDOW_CLOSE) {
            printf("close\n");
            fflush(stdout);
        }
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

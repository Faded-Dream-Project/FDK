/*
 * color_spaces.c — colours described in other spaces, shown in the
 * canvas's sRGB. One row per space: its primaries and secondaries, a
 * grey, a saturated colour and a gradient, each converted with
 * fdk_color_in; the Rec. 2100 row is HDR (PQ) tone mapped for an SDR
 * output. A colour outside the sRGB gamut clips channel by channel,
 * which is what the rows show: the primaries of the wide spaces become
 * the sRGB primaries, while colours inside the gamut keep their own
 * appearance. The terminal lists the conversions.
 *
 *   --frames N     draw N frames and exit        --dump FILE.ppm
 */
#include "args.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    fdk_color_space space;
    const char *label;
} row;

static const row rows[] = {
    { FDK_COLOR_SRGB, "sRGB (the canvas)" },
    { FDK_COLOR_DISPLAY_P3, "Display P3" },
    { FDK_COLOR_ADOBE_RGB, "Adobe RGB" },
    { FDK_COLOR_REC2020, "Rec. 2020" },
    { FDK_COLOR_REC2100_PQ, "Rec. 2100 PQ (HDR, tone mapped)" },
};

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
        .title = "FDK colour spaces",
        .width = 640,
        .height = 360,
        .app_id = "org.fadeddream.fdk.color_spaces",
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_font *font = fdk_font_load_default(14);
    fdk_canvas *cv = fdk_window_canvas(win);
    fdk_canvas_clear(cv, FDK_RGB(0x1c, 0x1c, 0x24));

    const int left = 150, row_h = 44, n_rows = (int)(sizeof rows / sizeof rows[0]);
    for (int r = 0; r < n_rows; r++) {
        int y = 20 + r * row_h;
        fdk_color_space space = rows[r].space;
        const char *name = rows[r].label;
        fdk_color_space_name(space, &name);
        fdk_canvas_draw_text(cv, font, 12, y + 14, name, -1, FDK_RGB(0xe0, 0xe0, 0xe0));
        /* primaries, secondaries, black, white */
        static const double swatches[8][3] = {
            { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 1, 1, 0 }, { 0, 1, 1 }, { 1, 0, 1 },
            { 0.5, 0.5, 0.5 }, { 1, 1, 1 },
        };
        for (int i = 0; i < 8; i++) {
            fdk_color c = fdk_color_in(space, swatches[i][0], swatches[i][1], swatches[i][2], 1.0);
            fdk_canvas_fill_rect(cv, left + i * 32, y, 30, 30, c);
        }
        /* a gradient of the space's own red-to-green mix */
        for (int x = 0; x < 240; x++) {
            double t = x / 239.0;
            fdk_color c = fdk_color_in(space, 1.0 - t, t, 0.25, 1.0);
            fdk_canvas_fill_rect(cv, left + 8 * 32 + 12 + x, y, 1, 30, c);
        }
        fdk_color red = fdk_color_in(space, 1, 0, 0, 1), green = fdk_color_in(space, 0, 1, 0, 1);
        printf("%s: red -> #%02x%02x%02x, green -> #%02x%02x%02x, half-grey -> #%02x%02x%02x\n",
               name, fdk_color_r(red), fdk_color_g(red), fdk_color_b(red), fdk_color_r(green),
               fdk_color_g(green), fdk_color_b(green),
               fdk_color_r(fdk_color_in(space, 0.5, 0.5, 0.5, 1)),
               fdk_color_g(fdk_color_in(space, 0.5, 0.5, 0.5, 1)),
               fdk_color_b(fdk_color_in(space, 0.5, 0.5, 0.5, 1)));
    }
    fdk_canvas_draw_text(cv, font, 12, 20 + n_rows * row_h + 14,
                         "Out-of-gamut colours clip to sRGB channel by channel.",
                         -1, FDK_RGB(0xa0, 0xa0, 0xb0));
    fdk_canvas_draw_text(cv, font, 12, 20 + n_rows * row_h + 34,
                         "Rec. 2100 PQ maps 203 cd/m² (diffuse white) to sRGB white.",
                         -1, FDK_RGB(0xa0, 0xa0, 0xb0));
    fdk_font_destroy(font);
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

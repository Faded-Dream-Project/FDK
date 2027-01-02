/*
 * wide_canvas — a window whose canvas is in Display P3, on a compositor
 * that manages colour (Wayland's colour management protocol). The
 * canvas stores its samples in that space, so the P3 primaries and
 * secondaries — colours outside the sRGB gamut — reach a wide display
 * as they are; the sRGB sources drawn next to them (the same swatches
 * converted with fdk_color_in, an 8-bit picture) are converted into the
 * space as they are drawn and look the same as on an sRGB display. A
 * 16-bit picture in Rec. 2020 is drawn converted into P3: what Rec. 2020
 * and P3 share keeps its colour, the rest clips to P3's gamut.
 *
 * Without the protocol (X11, a Wayland compositor without it) the window
 * is an sRGB one: fdk_window_color_space says so, and the picture shows
 * the same drawing clipped to sRGB — the fallback, not an error. The
 * terminal lists the window's space and the outputs' colour spaces.
 *
 *   --frames N     draw N frames and exit        --dump FILE.ppm (the sRGB view)
 */
#include "args.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

static const double swatches[8][3] = {
    { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 1, 1, 0 }, { 0, 1, 1 }, { 1, 0, 1 },
    { 0.5, 0.5, 0.5 }, { 1, 1, 1 },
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
        .title = "FDK wide canvas",
        .width = 600,
        .height = 300,
        .app_id = "org.fadeddream.fdk.wide_canvas",
        .color_space = FDK_COLOR_DISPLAY_P3,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    const char *space_name = "sRGB";
    fdk_color_space space = fdk_window_color_space(win);
    fdk_color_space_name(space, &space_name);
    fdk_canvas *cv = fdk_window_canvas(win);
    printf("window: canvas in %s (%d bits per channel)\n", space_name,
           fdk_canvas_get_depth(cv));
    int outputs = fdk_window_output_count(win);
    for (int i = 0; i < outputs; i++) {
        fdk_output_color oc = { .size = sizeof oc };
        if (fdk_window_output_color(win, i, &oc) == 0) {
            const char *name = "a space FDK does not name";
            if (oc.space != FDK_COLOR_COUNT)
                fdk_color_space_name(oc.space, &name);
            printf("output %d: %s%s", i, name, oc.hdr ? " (HDR)" : "");
            if (oc.max_luminance > 0)
                printf(", %.2f..%.0f cd/m²", oc.min_luminance, oc.max_luminance);
            printf("\n");
        } else {
            printf("output %d: the compositor does not tell its colour space\n", i);
        }
    }

    fdk_font *font = fdk_font_load_default(14);
    fdk_canvas_clear(cv, FDK_RGB(0x1c, 0x1c, 0x24));
    int x, y, w, h;
    fdk_window_content_rect(win, &x, &y, &w, &h);
    /* row 1: the P3 colours themselves, as components of the space */
    fdk_canvas_draw_text(cv, font, x + 12, y + 18,
                         space == FDK_COLOR_DISPLAY_P3
                             ? "Display P3 swatches, in the canvas's space"
                             : "Display P3 swatches, clipped to sRGB (no colour management here)",
                         -1, FDK_RGB(0xe0, 0xe0, 0xe0));
    for (int i = 0; i < 8; i++) {
        fdk_canvas_fill16(cv, x + 12 + i * 70, y + 30, 66, 50, FDK_COLOR_DISPLAY_P3,
                          swatches[i][0], swatches[i][1], swatches[i][2], 1.0);
    }
    /* row 2: the same colours as sRGB sources, converted into the canvas */
    fdk_canvas_draw_text(cv, font, x + 12, y + 108, "The same swatches as sRGB sources (clipped to sRGB)",
                         -1, FDK_RGB(0xe0, 0xe0, 0xe0));
    for (int i = 0; i < 8; i++) {
        fdk_color c = fdk_color_in(FDK_COLOR_DISPLAY_P3, swatches[i][0], swatches[i][1],
                                   swatches[i][2], 1.0);
        fdk_canvas_fill_rect(cv, x + 12 + i * 70, y + 120, 66, 50, c);
    }
    /* row 3: an sRGB picture and a Rec. 2020 one, both drawn into the canvas */
    fdk_image picture = { 64, 48, malloc(64 * 48 * sizeof *picture.pixels) };
    fdk_image16 wide = { 64, 48, malloc(64 * 48 * 4 * sizeof *wide.pixels) };
    if (picture.pixels && wide.pixels) {
        for (int py = 0; py < 48; py++)
            for (int px = 0; px < 64; px++) {
                double t = px / 63.0, u = py / 47.0;
                /* an sRGB picture: a red-to-blue gradient */
                picture.pixels[py * 64 + px] = FDK_RGB((unsigned char)(255 * (1 - t)),
                                                       (unsigned char)(255 * t * u),
                                                       (unsigned char)(255 * t));
                /* a Rec. 2020 picture: its samples are the components of
                 * the colour in that space (a red-to-green mix P3 cannot
                 * hold at the ends) */
                wide.pixels[(py * 64 + px) * 4] = (uint16_t)lround((1 - t) * 65535);
                wide.pixels[(py * 64 + px) * 4 + 1] = (uint16_t)lround(t * 65535);
                wide.pixels[(py * 64 + px) * 4 + 2] = (uint16_t)lround(0.25 * u * 65535);
                wide.pixels[(py * 64 + px) * 4 + 3] = 65535;
            }
        fdk_canvas_draw_text(cv, font, x + 12, y + 196, "An sRGB picture, and a Rec. 2020 one converted into the canvas",
                             -1, FDK_RGB(0xe0, 0xe0, 0xe0));
        fdk_canvas_draw_image(cv, &picture, x + 12, y + 208);
        fdk_canvas_draw_image16_as(cv, &wide, x + 92, y + 208, FDK_COLOR_REC2020);
    }
    free(picture.pixels);
    free(wide.pixels);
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

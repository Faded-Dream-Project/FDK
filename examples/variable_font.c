/*
 * variable_font.c — one variable font, every weight. The same line is
 * drawn at each coordinate of the font's weight axis, then at its named
 * instances; the terminal lists the axes and the instances. The font is
 * found among the system's fonts (a variable font with a weight axis);
 * without one the window says so.
 *
 *   --frames N     draw N frames and exit        --dump FILE.ppm
 */
#include "args.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the first installed variable font with a weight axis */
static fdk_font *find_variable(double px, fdk_variation_axis *axis)
{
    int n;
    fdk_font_info *infos = fdk_example_fonts(&n);
    fdk_font *found = NULL;
    for (int i = 0; i < n && !found; i++) {
        fdk_font *f = fdk_font_load_px(infos[i].path, 0, px);
        if (!f)
            continue;
        fdk_variation_axis axes[FDK_VAR_AXES_MAX];
        int na = fdk_font_variation_axes(f, axes, FDK_VAR_AXES_MAX);
        for (int a = 0; a < na && !found; a++)
            if (axes[a].tag == FDK_OT_TAG('w', 'g', 'h', 't')) {
                *axis = axes[a];
                found = f;
            }
        if (!found)
            fdk_font_destroy(f);
    }
    free(infos);
    return found;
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
        .title = "FDK variable font",
        .width = 640,
        .height = 400,
        .app_id = "org.fadeddream.fdk.variable_font",
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_canvas *cv = fdk_window_canvas(win);
    fdk_canvas_clear(cv, FDK_RGB(0x1c, 0x1c, 0x24));
    fdk_font *label = fdk_font_load_default_px(12);
    fdk_font_info info;
    fdk_variation_axis axis = { 0 };
    fdk_font *var = find_variable(40, &axis);
    if (!var) {
        /* below the window's own title bar, where the first row of
         * weights would be (a message under the bar is not seen) */
        fdk_canvas_draw_text(cv, label, 16, 76, "No variable font with a weight axis is installed.", -1,
                             FDK_RGB(0xf0, 0xf0, 0xf0));
    } else {
        char line[256];
        fdk_named_instance inst[16];
        int ni = fdk_font_named_instances(var, inst, 16);
        snprintf(line, sizeof line, "%s: %c%c%c%c %.0f..%.0f, named instances %s .. %s",
                 (fdk_font_get_info(var, &info), info.family),
                 axis.tag >> 24, axis.tag >> 16 & 255, axis.tag >> 8 & 255, axis.tag & 255,
                 axis.minimum, axis.maximum, ni ? inst[0].name : "-", ni ? inst[ni - 1].name : "-");
        fdk_canvas_draw_text(cv, label, 16, 64, line, -1, FDK_RGB(0xa0, 0xa0, 0xb0));
        printf("%s\n", line);
        int y = 110;
        for (double w = axis.minimum; w <= axis.maximum + 0.5; w += (axis.maximum - axis.minimum) / 4) {
            fdk_font_set_variation(var, axis.tag, w);
            snprintf(line, sizeof line, "%.0f", w);
            fdk_canvas_draw_text(cv, label, 16, y, line, -1, FDK_RGB(0x80, 0x80, 0x90));
            fdk_canvas_draw_text(cv, var, 60, y, "Weight without a new font file", -1,
                                 FDK_RGB(0xf0, 0xf0, 0xf0));
            y += 56;
        }
        fdk_font_destroy(var);
    }
    fdk_font_destroy(label);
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

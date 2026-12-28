/*
 * svg_animation — animated SVG icons: a subset of SMIL (animate,
 * animateTransform and set inside a shape) played two ways. The image
 * widget plays the frames of an animated picture made from the document
 * (its own timer, loop count and reduced-motion rule); or the
 * application draws the document at a time of its own on every frame.
 *
 * The window shows a looping spinner and a progress bar that runs once
 * and freezes (both in image widgets), and a pulse drawn on the canvas
 * from the event loop's clock.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"
#include "args.h"

/* eight bars whose opacity swings in turn: the classic spinner */
static const char *spinner =
    "<svg viewBox='0 0 24 24'>"
    "<rect x='11' y='2' width='2' height='6' rx='1' fill='currentColor' opacity='0.2'>"
    "<animate attributeName='opacity' values='0.2;1;0.2' dur='1' repeatCount='indefinite'/></rect>"
    "<rect x='11' y='2' width='2' height='6' rx='1' fill='currentColor' opacity='0.2' transform='rotate(45 12 12)'>"
    "<animate attributeName='opacity' values='0.2;1;0.2' dur='1' begin='0.125s' repeatCount='indefinite'/></rect>"
    "<rect x='11' y='2' width='2' height='6' rx='1' fill='currentColor' opacity='0.2' transform='rotate(90 12 12)'>"
    "<animate attributeName='opacity' values='0.2;1;0.2' dur='1' begin='0.25s' repeatCount='indefinite'/></rect>"
    "<rect x='11' y='2' width='2' height='6' rx='1' fill='currentColor' opacity='0.2' transform='rotate(135 12 12)'>"
    "<animate attributeName='opacity' values='0.2;1;0.2' dur='1' begin='0.375s' repeatCount='indefinite'/></rect>"
    "<rect x='11' y='2' width='2' height='6' rx='1' fill='currentColor' opacity='0.2' transform='rotate(180 12 12)'>"
    "<animate attributeName='opacity' values='0.2;1;0.2' dur='1' begin='0.5s' repeatCount='indefinite'/></rect>"
    "<rect x='11' y='2' width='2' height='6' rx='1' fill='currentColor' opacity='0.2' transform='rotate(225 12 12)'>"
    "<animate attributeName='opacity' values='0.2;1;0.2' dur='1' begin='0.625s' repeatCount='indefinite'/></rect>"
    "<rect x='11' y='2' width='2' height='6' rx='1' fill='currentColor' opacity='0.2' transform='rotate(270 12 12)'>"
    "<animate attributeName='opacity' values='0.2;1;0.2' dur='1' begin='0.75s' repeatCount='indefinite'/></rect>"
    "<rect x='11' y='2' width='2' height='6' rx='1' fill='currentColor' opacity='0.2' transform='rotate(315 12 12)'>"
    "<animate attributeName='opacity' values='0.2;1;0.2' dur='1' begin='0.875s' repeatCount='indefinite'/></rect>"
    "</svg>";

/* a bar that fills in two seconds and stays full */
static const char *progress =
    "<svg viewBox='0 0 24 24'>"
    "<rect x='1' y='9' width='22' height='6' rx='1' fill='currentColor' opacity='0.25'/>"
    "<rect x='2' y='10' width='0' height='4' rx='1' fill='currentColor'>"
    "<animate attributeName='width' from='0' to='20' dur='2' fill='freeze'/></rect>"
    "</svg>";

/* a dot growing and fading, for ever */
static const char *pulse =
    "<svg viewBox='0 0 24 24'>"
    "<circle cx='12' cy='12' r='4' fill='currentColor'><animate attributeName='r' values='4;11;4' dur='1.5' repeatCount='indefinite'/></circle>"
    "</svg>";

static fdk_widget *picture(fdk_widget *parent, const char *svg, const char *name, fdk_color color, int fps)
{
    fdk_svg_animation *a = fdk_svg_animation_load(svg);
    if (!a) {
        fprintf(stderr, "%s: %s\n", name, fdk_last_error());
        return NULL;
    }
    fdk_anim_image *frames = fdk_svg_animation_frames(a, 64, color, fps);
    if (!frames) {
        fprintf(stderr, "%s: %s\n", name, fdk_last_error());
        fdk_svg_animation_free(a);
        return NULL;
    }
    printf("%s: %d frames, loop %d, duration %g s\n", name, fdk_anim_image_frame_count(frames),
           fdk_anim_image_loop_count(frames), fdk_svg_animation_duration(a));
    fdk_widget *w = fdk_widget_add(parent, FDK_W_IMAGE);
    fdk_widget_set_image_scaled(w, true);
    fdk_widget_set_size(w, 64, 64);
    fdk_widget_set_anim_image(w, frames);
    fdk_anim_image_free(frames);
    fdk_svg_animation_free(a);
    return w;
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 2;
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_design design;
    fdk_design_current(&design);

    fdk_window_desc desc = {
        .width = 360, .height = 160,
        .min_width = 240, .min_height = 120,
        .title = "FDK SVG animation",
        .resizable = true,
        .csd = fdk_example_csd(&args),
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_H, FDK_ALIGN_CENTER, 24, 16);
    picture(root, spinner, "spinner", design.theme.text, 30);
    picture(root, progress, "progress", design.theme.accent, 30);

    fdk_svg_animation *beat = fdk_svg_animation_load(pulse);
    if (!beat) {
        fprintf(stderr, "pulse: %s\n", fdk_last_error());
        return 1;
    }
    printf("pulse: loops %d\n", fdk_svg_animation_loops(beat));

    fdk_event ev;
    int frame = 0;
    uint64_t start = fdk_time_ms();
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        /* the pulse follows the clock of the loop: drawn at a time */
        fdk_svg_animation_draw(beat, fdk_window_canvas(win), desc.width - 96, 48, 64, design.theme.text,
                               (fdk_time_ms() - start) / 1000.0);
        if (args.frames > 0 && ++frame >= args.frames)
            break;
        if (!fdk_wait_event(&ev, args.frames > 0 ? 16 : 16))
            continue;
        if (ev.type == FDK_EVENT_WINDOW_CLOSE ||
            (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
             (ev.as.key.sym == FDK_KEY_ESCAPE || ev.as.key.codepoint == 'q')))
            break;
        fdk_widget_dispatch(win, &ev);
    }
    if (args.dump)
        fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump);
    fdk_svg_animation_free(beat);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

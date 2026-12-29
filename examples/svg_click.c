/*
 * svg_click — click targets in an SVG. Named shapes (a play triangle,
 * two pause bars sharing an id and a stop disc) are drawn on the window
 * canvas as one document; fdk_svg_hit_test tells which shape is under
 * the pointer, fdk_svg_shape_id its id, the cursor becomes a pointer
 * over one, and a click selects the id: its shapes are drawn again in
 * the accent colour, each as a document of its own.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"
#include "args.h"

#define ICON_X 40
#define ICON_Y 90
#define ICON_SIZE 96

/* the shapes of the document, in order; the document joins them */
static const char *parts[] = {
    "<path id='play' fill='currentColor' d='M6 10 L22 24 L6 38 Z'/>",
    "<rect id='pause' fill='currentColor' x='28' y='10' width='4' height='28'/>",
    "<rect id='pause' fill='currentColor' x='36' y='10' width='4' height='28'/>",
    "<circle id='stop' fill='currentColor' cx='40' cy='40' r='6'/>",
};
#define N_PARTS (sizeof parts / sizeof *parts)

/* one shape, or the whole document, wrapped for the SVG parser; NULL
 * when it does not fit the buffer */
static char wrapped[1024];
static const char *svg_of(const char *body)
{
    int n = snprintf(wrapped, sizeof wrapped, "<svg viewBox='0 0 48 48'>%s</svg>", body);
    return n < 0 || (size_t)n >= sizeof wrapped ? NULL : wrapped;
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

    char body[1024] = "";
    for (size_t i = 0; i < N_PARTS; i++)
        strcat(body, parts[i]);
    const char *document = svg_of(body);
    fdk_svg_animation *doc = document ? fdk_svg_animation_load(document) : NULL;
    if (!doc) {
        fprintf(stderr, "svg: %s\n", fdk_last_error());
        return 1;
    }
    int shapes = fdk_svg_shape_count(doc);
    printf("shapes: %d\n", shapes);
    char ids[N_PARTS][32] = {{0}};
    for (int i = 0; i < shapes && (size_t)i < N_PARTS; i++) {
        char *id = fdk_svg_shape_id(doc, i);
        snprintf(ids[i], sizeof ids[i], "%s", id ? id : "");
        free(id);
        printf("shape %d: %s\n", i, ids[i]);
    }

    fdk_window_desc desc = {
        .width = 360, .height = 230,
        .min_width = 240, .min_height = 160,
        .title = "FDK SVG click targets",
        .resizable = true,
        .csd = fdk_example_csd(&args),
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_END, 8, 8);
    fdk_widget *status = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(status, "Move over the shapes; click one");

    fdk_canvas *cv = fdk_window_canvas(win);
    int selected = -1;
    fdk_event ev;
    int frame = 0;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        /* the document in the text colour, then the selected id's shapes
         * in the accent colour */
        fdk_canvas_draw_svg(cv, ICON_X, ICON_Y, ICON_SIZE, document, design.theme.text);
        for (size_t i = 0; i < N_PARTS; i++)
            if (selected >= 0 && (size_t)selected < N_PARTS && !strcmp(ids[i], ids[selected])) {
                const char *part = svg_of(parts[i]);
                if (part)
                    fdk_canvas_draw_svg(cv, ICON_X, ICON_Y, ICON_SIZE, part, design.theme.accent);
            }
        if (args.frames > 0 && ++frame >= args.frames)
            break;
        if (!fdk_wait_event(&ev, args.frames > 0 ? 16 : -1))
            continue;
        if (ev.type == FDK_EVENT_WINDOW_CLOSE ||
            (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
             (ev.as.key.sym == FDK_KEY_ESCAPE || ev.as.key.codepoint == 'q')))
            break;
        if (ev.type == FDK_EVENT_POINTER_MOTION || ev.type == FDK_EVENT_POINTER_BUTTON) {
            bool motion = ev.type == FDK_EVENT_POINTER_MOTION;
            int x = motion ? ev.as.motion.x : ev.as.button.x;
            int y = motion ? ev.as.motion.y : ev.as.button.y;
            int hit = fdk_svg_hit_test(doc, ICON_X, ICON_Y, ICON_SIZE, x, y, 0);
            if (motion)
                fdk_window_set_cursor(win, hit >= 0 ? FDK_CURSOR_POINTER : FDK_CURSOR_DEFAULT);
            else if (ev.as.button.down && ev.as.button.button == 1) {
                selected = hit;
                printf("clicked %s\n", hit >= 0 && (size_t)hit < N_PARTS ? ids[hit] : "nothing");
            }
            char text[128];
            if (!motion && ev.as.button.down)
                snprintf(text, sizeof text, "selected: %s", selected >= 0 && (size_t)selected < N_PARTS ? ids[selected] : "nothing");
            else
                snprintf(text, sizeof text, "under the pointer: %s", hit >= 0 && (size_t)hit < N_PARTS ? ids[hit] : "nothing");
            fdk_widget_set_text(status, text);
        }
        fdk_widget_dispatch(win, &ev);
    }
    if (args.dump)
        fdk_canvas_write_ppm(cv, args.dump);
    fdk_svg_animation_free(doc);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

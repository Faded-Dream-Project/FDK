/*
 * embedded — pictures and fonts compiled into the program. The build
 * runs tools/fdkres on examples/data/logo.png and a generated font and
 * links the table it writes (embedded_res.c) into this example; the
 * memory loaders decode the entries exactly as they would decode files.
 * Without the generated table (the Windows cross-build, which has no
 * host tool) the example says so and draws a built-in SVG instead.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("embedded_res.h")
#include "embedded_res.h" /* the table fdkres wrote */
#define FDK_EMBEDDED_TABLE 1
#endif
#endif

#include "fdk/fdk.h"
#include "args.h"

static const char *fallback_icon =
    "<svg viewBox='0 0 8 8'><circle cx='4' cy='4' r='3' fill='currentColor'/></svg>";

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
        .width = 320, .height = 160,
        .min_width = 240, .min_height = 120,
        .title = "FDK embedded resources",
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
    fdk_widget *image = fdk_widget_add(root, FDK_W_IMAGE);
    fdk_widget_set_size(image, 64, 64);
    fdk_widget_set_image_scaled(image, true);
    fdk_widget *label = fdk_widget_add(root, FDK_W_LABEL);

    fdk_canvas *cv = fdk_window_canvas(win);
    fdk_font *font = NULL;
    fdk_text_span span = { NULL, "ABC", 0, 0, false, false }; /* the generated font draws A, B and C; other letters are squares */
#ifdef FDK_EMBEDDED_TABLE
    /* the picture: decoded from the table, drawn by the image widget */
    const fdk_resource *logo = fdk_resource_find(fdk_resources, fdk_resource_count, "logo.png");
    fdk_image img;
    if (logo && fdk_image_load_mem(logo->data, logo->size, &img) == 0) {
        printf("embedded logo.png %dx%d pixel=%08x\n", img.w, img.h, img.pixels[3 * img.w + 3]);
        fdk_widget_set_image(image, &img);
        fdk_image_free(&img);
    } else {
        printf("logo.png missing or undecodable: %s\n", fdk_last_error());
    }
    /* the font: a word drawn on the canvas */
    const fdk_resource *ttf = fdk_resource_find(fdk_resources, fdk_resource_count, "font.ttf");
    if (ttf)
        font = fdk_font_load_mem(ttf->data, ttf->size, 0, 24);
    if (font) {
        fdk_font_info info;
        fdk_font_get_info(font, &info);
        printf("embedded font.ttf family=%s style=%s ascent=%d\n", info.family, info.style,
               fdk_font_ascent(font));
        span.font = font;
        span.foreground = design.theme.text;
        fdk_widget_set_text(label, "the embedded font writes on the canvas");
    } else {
        printf("font.ttf missing or undecodable: %s\n", fdk_last_error());
    }
#else
    printf("no resource table: built without fdkres\n");
    fdk_widget_set_text(label, "built without fdkres: a built-in icon instead");
#endif

    fdk_event ev;
    int frame = 0;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        if (font)
            fdk_canvas_draw_spans(cv, 240, 140, &span, 1);
        else /* without the table (or the font): an icon written in the source */
            fdk_canvas_draw_svg(cv, 128, 48, 64, fallback_icon, design.theme.accent);
        if (args.frames > 0 && ++frame >= args.frames)
            break;
        if (!fdk_wait_event(&ev, args.frames > 0 ? 16 : -1))
            continue;
        if (ev.type == FDK_EVENT_WINDOW_CLOSE ||
            (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
             (ev.as.key.sym == FDK_KEY_ESCAPE || ev.as.key.codepoint == 'q')))
            break;
        fdk_widget_dispatch(win, &ev);
    }
    if (args.dump)
        fdk_canvas_write_ppm(cv, args.dump);
    fdk_font_destroy(font);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

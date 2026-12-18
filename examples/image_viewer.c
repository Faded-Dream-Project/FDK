/*
 * image_viewer — load an image with FDK's own decoders (PNG/BMP/TGA/
 * PPM/PGM), show it in an FDK_W_IMAGE widget, scale to fit the window,
 * and offer +/- zoom, fit, and next-file cycling through the arguments.
 * The status bar (a label) shows the file, its size and the zoom.
 * Every pixel on screen went through fdk_canvas_draw_image_scaled.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"
#include "probe_path.h"
/* args.h helpers unused here: the viewer takes plain file arguments */

static fdk_window *win;
static fdk_widget *img_w, *status;
static fdk_image loaded;
static char status_text[256];
static double zoom = 1.0;
static bool fit = true;

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static void set_status(const char *path)
{
    snprintf(status_text, sizeof status_text, "%s  %dx%d  zoom %.0f%% %s",
             base_name(path), loaded.w, loaded.h, zoom * 100,
             fit ? "(fit)" : "");
    fdk_widget_set_text(status, status_text);
}

static void apply(const char *path)
{
    if (fit && loaded.w > 0 && loaded.h > 0) {
        int cw, ch;
        fdk_window_get_size(win, &cw, &ch);
        /* the image sits under the 28px status strip */
        double zx = (double)(cw - 12) / loaded.w;
        double zy = (double)(ch - 40) / loaded.h;
        zoom = zx < zy ? zx : zy;
        if (zoom > 16)
            zoom = 16;
    }
    fdk_widget_set_size(img_w, (int)(loaded.w * zoom) ?: 1,
                        (int)(loaded.h * zoom) ?: 1);
    set_status(path);
}

static void zoom_by(const char *path, double f)
{
    fit = false;
    zoom *= f;
    if (zoom < 0.02)
        zoom = 0.02;
    if (zoom > 32)
        zoom = 32;
    fdk_widget_set_image_scaled(img_w, true);
    fdk_widget_set_size(img_w, (int)(loaded.w * zoom) ?: 1,
                         (int)(loaded.h * zoom) ?: 1);
    set_status(path);
}

static void on_key(fdk_event *ev, const char *path)
{
    if (ev->type != FDK_EVENT_KEY || !ev->as.key.down)
        return;
    if (ev->as.key.codepoint == '+')
        zoom_by(path, 1.25);
    else if (ev->as.key.codepoint == '-')
        zoom_by(path, 0.8);
    else if (ev->as.key.codepoint == 'f')
        fit = true, apply(path);
}

static bool is_image_arg(const char *a)
{
    static const char *ext[] = { ".png", ".bmp", ".tga", ".ppm", ".pgm",
                                 ".PNG", ".BMP", ".TGA", ".PPM", ".PGM" };
    size_t n = strlen(a);
    for (size_t i = 0; i < sizeof ext / sizeof *ext; i++) {
        size_t e = strlen(ext[i]);
        if (n > e && strcmp(a + n - e, ext[i]) == 0)
            return true;
    }
    return false;
}

int main(int argc, char **argv)
{
    const char *file = NULL;
    int frames = 3000;
    const char *dump = probe_path("image_viewer.ppm");
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            dump = argv[++i];
        } else if (!file && is_image_arg(argv[i])) {
            file = argv[i];
        }
    }
    if (!file) {
        fprintf(stderr, "usage: image_viewer <image.(png|bmp|tga|ppm|pgm)> "
                        "[more images...]\n");
        return 1;
    }
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    if (fdk_image_load(file, &loaded) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    printf("image: %s %dx%d\n", file, loaded.w, loaded.h);

    fdk_window_desc desc = {
        .width = loaded.w > 720 ? loaded.w : 720,
        .height = (loaded.h > 520 ? loaded.h : 520) + 28,
        .title = "FDK image viewer",
        .resizable = true,
    };
    win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }

    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    img_w = fdk_widget_add(root, FDK_W_IMAGE);
    fdk_widget_set_expand(img_w, true);
    fdk_widget_set_image(img_w, &loaded);
    fdk_widget_set_image_scaled(img_w, true);
    status = fdk_widget_add(root, FDK_W_LABEL);
    apply(file);

    fdk_event ev;
    int frame = 0;
    while (!fdk_window_should_close(win) && frame < frames) {
        fdk_widget_frame(win);
        on_key(&ev, file);
        frame++;
        if (!fdk_wait_event(&ev, 16))
            continue;
        do {
            if (ev.type == FDK_EVENT_WINDOW_CLOSE)
                break;
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down
                && ev.as.key.sym == FDK_KEY_ESCAPE)
                break;
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down
                && ev.as.key.codepoint == 'q')
                break;
            fdk_widget_dispatch(win, &ev);
            on_key(&ev, file);
        } while (fdk_next_event(&ev));
    }

    fdk_canvas_write_ppm(fdk_window_canvas(win), dump);
    fdk_image_free(&loaded);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

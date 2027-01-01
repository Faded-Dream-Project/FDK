/*
 * image_viewer — load an image with FDK's own decoders (PNG/JPEG/GIF/WebP/TIFF/ICO/BMP/TGA/
 * PPM/PGM), show it in an FDK_W_IMAGE widget, scale to fit the window,
 * and offer +/- zoom and fit.
 * The status bar (a label) shows the file, its size and the zoom, and
 * what the file says about itself: an embedded ICC profile (which the
 * loader converted the pixels through when it is a matrix/TRC RGB one)
 * and the text metadata, through fdk_image_info_load.
 * Every pixel on screen went through fdk_canvas_draw_image_scaled.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"
/* args.h helpers unused here: the viewer takes plain file arguments */

static fdk_window *win;
static fdk_widget *img_w, *status, *viewport;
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
    char extra[192] = "";
    size_t used = 0;
    fdk_image_info *info = fdk_image_info_load(path);
    if (info) {
        size_t icc_len = 0;
        fdk_icc_summary sum;
        if (fdk_image_info_icc(info, &icc_len) && fdk_image_info_icc_summary(info, &sum))
            used = (size_t)snprintf(extra, sizeof extra, "  %s: %s", sum.matrix_rgb ? "converted through" : "profile",
                                    sum.description);
        int n = fdk_image_info_text_count(info);
        if (n) {
            const char *key, *value;
            fdk_image_info_text(info, 0, &key, &value);
            used += (size_t)snprintf(extra + used, sizeof extra - used, "%s%s: %s%s", used ? ", " : "  ", key, value,
                                     n > 1 ? ", ..." : "");
        }
        fdk_image_info_free(info);
    }
    snprintf(status_text, sizeof status_text, "%s  %dx%d  zoom %.0f%% %s%s",
             base_name(path), loaded.w, loaded.h, zoom * 100,
             fit ? "(fit)" : "", extra);
    fdk_widget_set_text(status, status_text);
}

static void apply(const char *path)
{
    double scale = fdk_window_scale(win);
    if (fit) {
        int cw, ch;
        fdk_widget_rect(viewport, NULL, NULL, &cw, &ch);
        double zx = (double)(cw - 8) / loaded.w;
        double zy = (double)(ch - 8) / loaded.h;
        zoom = zx < zy ? zx : zy;
        if (zoom > 16) zoom = 16;
        if (zoom <= 0) zoom = 0.01;
        fdk_widget_set_scroll(viewport, 0);
    }
    int w = (int)(loaded.w * zoom / scale);
    int h = (int)(loaded.h * zoom / scale);
    fdk_widget_set_size(img_w, w > 0 ? w : 1, h > 0 ? h : 1);
    set_status(path);
}

static void zoom_by(const char *path, double factor)
{
    fit = false;
    zoom *= factor;
    if (zoom < 0.02) zoom = 0.02;
    if (zoom > 32) zoom = 32;
    apply(path);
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
    static const char *ext[] = { ".png", ".jpg", ".jpeg", ".gif", ".webp", ".tif", ".tiff", ".ico",
                                 ".cur", ".bmp", ".tga", ".ppm", ".pgm", ".PNG", ".JPG", ".JPEG", ".GIF",
                                 ".WEBP", ".TIF", ".TIFF", ".ICO", ".CUR", ".BMP", ".TGA", ".PPM", ".PGM" };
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
    int frames = 0;
    const char *dump = NULL;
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
        fprintf(stderr, "usage: image_viewer <image.(png|jpg|gif|webp|tif|ico|bmp|tga|ppm|pgm)> "
                        "[--frames N] [--dump FILE.ppm]\n");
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
        .width = 720, .height = 548,
        .min_width = 240, .min_height = 180,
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
    viewport = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(viewport, FDK_DIR_V, FDK_ALIGN_CENTER, 0, 0);
    fdk_widget_set_scrolled(viewport, true);
    fdk_widget_set_expand(viewport, true);
    img_w = fdk_widget_add(viewport, FDK_W_IMAGE);
    fdk_widget_set_image(img_w, &loaded);
    fdk_widget_set_image_scaled(img_w, true);
    /* an animated GIF or WebP plays in the widget; `loaded` keeps its
     * first frame for the zoom arithmetic */
    fdk_anim_image *anim = NULL;
    size_t flen = strlen(file);
    bool animated_ext = flen > 4 && strcmp(file + flen - 4, ".gif") == 0;
    if (!animated_ext && flen > 5)
        animated_ext = strcmp(file + flen - 5, ".webp") == 0 ||
                       strcmp(file + flen - 5, ".WEBP") == 0;
    if (animated_ext) {
        anim = fdk_anim_image_load(file);
        if (anim) {
            printf("animation: %d frames, loop %d\n", fdk_anim_image_frame_count(anim),
                   fdk_anim_image_loop_count(anim));
            fdk_widget_set_anim_image(img_w, anim);
        }
    }
    status = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_label_ellipsize(status, true);
    set_status(file);
    apply(file);

    fdk_event ev;
    int frame = 0;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        if (frames > 0 && ++frame >= frames)
            break;
        if (!fdk_wait_event(&ev, frames > 0 ? 16 : -1))
            continue;
        if (ev.type == FDK_EVENT_WINDOW_CLOSE ||
            (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
             (ev.as.key.sym == FDK_KEY_ESCAPE || ev.as.key.codepoint == 'q')))
            break;
        fdk_widget_dispatch(win, &ev);
        if (ev.type == FDK_EVENT_WINDOW_RESIZE && fit) {
            fdk_widget_frame(win);
            apply(file);
        }
        on_key(&ev, file);
    }

    if (dump)
        fdk_canvas_write_ppm(fdk_window_canvas(win), dump);
    fdk_anim_image_free(anim);
    fdk_image_free(&loaded);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

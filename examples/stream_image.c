/*
 * stream_image — incremental decoding: an image arrives in pieces and
 * the window shows the picture as far as the bytes allow it.
 *
 * The file is read in pieces of six kilobytes, one every 40 ms (a slow
 * download), and pushed through an fdk_image_stream. A PNG that is not
 * interlaced shows its rows as they decode — the image widget grows
 * with them — and every format shows its complete picture at the end,
 * oriented and colour-managed as fdk_image_load would give it. The
 * status line says how many bytes arrived and how many rows decoded.
 *
 * Without an argument the example writes a 320x240 PNG of its own
 * (stream_image.png) to stream.
 *
 * Usage: ./build/examples/stream_image [image] [--frames N]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"

#define PIECE 6144
#define INTERVAL 40

static fdk_window *win;
static fdk_widget *img_w, *status;
static fdk_image_stream *stream;
static fdk_image shown;
static FILE *fp;
static long size, sent;
static unsigned pieces;
static fdk_timer timer;
static char status_text[256];

static void set_status(void)
{
    const fdk_image *img = fdk_image_stream_image(stream);
    snprintf(status_text, sizeof status_text, "%ld of %ld bytes (%u pieces)  %s  %dx%d", sent, size, pieces,
             fdk_image_stream_status(stream) == FDK_STREAM_DONE    ? "complete"
             : fdk_image_stream_status(stream) == FDK_STREAM_ERROR ? fdk_last_error()
             : fdk_image_stream_status(stream) == FDK_STREAM_ROWS  ? "rows decoding"
                                                                   : "waiting for the header",
             img ? img->w : 0, img ? img->h : 0);
    fdk_widget_set_text(status, status_text);
}

/* the picture so far goes into the widget (the stream's pixels are
 * borrowed only until the next push) */
static void show(void)
{
    const fdk_image *img = fdk_image_stream_image(stream);
    if (!img)
        return;
    uint32_t *pixels = realloc(shown.pixels, (size_t)img->w * img->h * sizeof *pixels);
    if (!pixels)
        return;
    shown.pixels = pixels;
    shown.w = img->w;
    shown.h = img->h;
    memcpy(shown.pixels, img->pixels, (size_t)img->w * img->h * sizeof *pixels);
    double scale = fdk_window_scale(win);
    double fit = 320.0 / shown.w < 1 ? 320.0 / shown.w : 1;
    fdk_widget_set_size(img_w, (int)(shown.w * fit / scale), (int)(shown.h * fit / scale));
    fdk_widget_set_image(img_w, &shown);
}

static void on_piece(void *user)
{
    (void)user;
    unsigned char buf[PIECE];
    size_t n = fread(buf, 1, sizeof buf, fp);
    if (!n) {
        fdk_image_stream_finish(stream);
        fdk_timer_cancel(timer);
        show();
        set_status();
        return;
    }
    if (!fdk_image_stream_push(stream, buf, n)) {
        fprintf(stderr, "stream_image: %s\n", fdk_last_error());
        fdk_timer_cancel(timer);
        show();
        set_status();
        return;
    }
    sent += (long)n;
    pieces++;
    show();
    set_status();
}

/* a picture of its own: a gradient with a few shapes, as a PNG file */
static int write_picture(const char *path)
{
    enum { W = 320, H = 240 };
    fdk_image img = { W, H, NULL };
    img.pixels = malloc((size_t)W * H * sizeof *img.pixels);
    if (!img.pixels)
        return -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            double dx = x - 160, dy = y - 120;
            bool disc = dx * dx + dy * dy < 60 * 60;
            img.pixels[y * W + x] = 0xFF000000u | ((uint32_t)(x * 255 / W) << 16) |
                                   ((uint32_t)(y * 255 / H) << 8) | (disc ? 0xC0u : (uint32_t)((x + y) % 256));
        }
    unsigned char *png = NULL;
    size_t n = fdk_png_encode(&img, &png);
    free(img.pixels);
    if (!n)
        return -1;
    FILE *out = fopen(path, "wb");
    bool ok = out && fwrite(png, 1, n, out) == n;
    if (out)
        fclose(out);
    free(png);
    return ok ? 0 : -1;
}

int main(int argc, char **argv)
{
    const char *file = NULL;
    int frames = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            frames = atoi(argv[++i]);
        else if (!file)
            file = argv[i];
    }
    if (!file) {
        file = "stream_image.png";
        if (write_picture(file) != 0) {
            fprintf(stderr, "stream_image: cannot write %s\n", file);
            return 1;
        }
    }
    fp = fopen(file, "rb");
    if (!fp) {
        fprintf(stderr, "stream_image: cannot read %s\n", file);
        return 1;
    }
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    stream = fdk_image_stream_create();
    if (!stream) {
        fprintf(stderr, "stream_image: out of memory\n");
        return 1;
    }

    fdk_window_desc desc = {
        .width = 480, .height = 360, .min_width = 240, .min_height = 180,
        .title = "FDK image stream", .resizable = true,
    };
    win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *viewport = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(viewport, FDK_DIR_V, FDK_ALIGN_CENTER, 0, 0);
    fdk_widget_set_expand(viewport, true);
    img_w = fdk_widget_add(viewport, FDK_W_IMAGE);
    fdk_widget_set_image_scaled(img_w, true);
    status = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_label_ellipsize(status, true);
    set_status();

    timer = fdk_timer_every(INTERVAL, on_piece, NULL);
    if (timer == FDK_TIMER_NONE) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    int frame = 0;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        if (frames > 0 && ++frame >= frames)
            break;
        fdk_event ev;
        if (!fdk_wait_event(&ev, frames > 0 ? INTERVAL : -1))
            break;
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down && ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }
    fdk_timer_cancel(timer);
    printf("stream: %ld of %ld bytes, %u pieces, status %d\n", sent, size, pieces,
           fdk_image_stream_status(stream));
    free(shown.pixels);
    fdk_image_stream_destroy(stream);
    fclose(fp);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

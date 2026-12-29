/*
 * async_image — load an image on a worker thread: the window appears at
 * once with "loading" and the decode's progress, and the picture arrives
 * through the event loop when fdk_image_load_async is done. Several
 * files load at once, one request each, into one image widget per file.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#include "fdk/fdk.h"
#include "args.h"

static void sleep_ms(long ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts = { 0, ms * 1000000L };
    nanosleep(&ts, NULL);
#endif
}

#define MAX_FILES 6

typedef struct {
    fdk_widget *status, *image;
    fdk_image_request *request;
    const char *name;
    bool shown;
} slot;
static slot slots[MAX_FILES];
static int n_slots;

static void on_progress(void *user, double fraction)
{
    slot *s = user;
    if (s->shown)
        return; /* a late report after the picture arrived */
    char text[128];
    snprintf(text, sizeof text, "%s: loading %d%%", s->name, (int)(fraction * 100));
    fdk_widget_set_text(s->status, text);
}

static void on_loaded(void *user, fdk_image *image, const char *error)
{
    slot *s = user;
    char text[128];
    if (image) {
        fdk_widget_set_image(s->image, image); /* copies the picture */
        fdk_widget_set_image_scaled(s->image, true);
        fdk_widget_set_size(s->image, image->w > 160 ? 160 : image->w, image->h > 120 ? 120 : image->h);
        snprintf(text, sizeof text, "%s: %dx%d", s->name, image->w, image->h);
        printf("loaded %s %dx%d\n", s->name, image->w, image->h);
        s->shown = true;
    } else {
        snprintf(text, sizeof text, "%s: %s", s->name, error ? error : "failed");
        printf("failed %s: %s\n", s->name, error ? error : "");
    }
    fdk_widget_set_text(s->status, text);
    s->request = NULL; /* the request is released now */
}

int main(int argc, char **argv)
{
    const char *files[MAX_FILES];
    int n_files = 0;
    int kept = 1;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-' && !fdk_example_takes_value(argv[i - 1]) && n_files < MAX_FILES)
            files[n_files++] = argv[i];
        else
            argv[kept++] = argv[i];
    }
    argv[kept] = NULL;
    fdk_example_args args;
    if (!fdk_example_parse(&args, kept, argv))
        return 2;
    if (!n_files) {
        fprintf(stderr, "usage: async_image <image> [image ...] [--frames N] [--dump FILE.ppm]\n");
        return 1;
    }
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc desc = {
        .width = 360 + 180 * (n_files - 1), .height = 240,
        .min_width = 240, .min_height = 160,
        .title = "FDK async image",
        .resizable = true,
        .csd = fdk_example_csd(&args),
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_H, FDK_ALIGN_CENTER, 12, 12);
    for (int i = 0; i < n_files; i++) {
        fdk_widget *column = fdk_widget_add(root, FDK_W_CONTAINER);
        fdk_widget_set_layout(column, FDK_DIR_V, FDK_ALIGN_CENTER, 8, 0);
        slots[i].image = fdk_widget_add(column, FDK_W_IMAGE);
        fdk_widget_set_size(slots[i].image, 160, 120);
        slots[i].status = fdk_widget_add(column, FDK_W_LABEL);
        const char *slash = strrchr(files[i], '/');
        slots[i].name = slash ? slash + 1 : files[i];
        char text[128];
        snprintf(text, sizeof text, "%s: loading", slots[i].name);
        fdk_widget_set_text(slots[i].status, text);
        slots[i].request = fdk_image_load_async(files[i], on_loaded, on_progress, &slots[i]);
        if (!slots[i].request)
            fprintf(stderr, "%s: %s\n", files[i], fdk_last_error());
    }
    n_slots = n_files;

    fdk_event ev;
    int frame = 0;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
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
    /* give the requests still running a moment to finish, then cancel
     * the rest: their callbacks never run */
    for (int spin = 0; spin < 100; spin++) {
        bool pending = false;
        for (int i = 0; i < n_slots; i++)
            pending = pending || slots[i].request;
        if (!pending)
            break;
        fdk_async_poll();
        sleep_ms(10);
    }
    for (int i = 0; i < n_slots; i++)
        fdk_image_load_cancel(slots[i].request);
    if (args.dump)
        fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

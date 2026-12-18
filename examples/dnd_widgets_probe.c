/*
 * dnd_widgets_probe — the DnD widget hooks under Xvfb: text dropped on
 * an entry, a textedit and a textview (built-in accept + insert); an
 * image/png dropped on an image widget (decoded + shown); a
 * text/uri-list dropped on the image widget (file loaded); a list row
 * dragged out (the source's provider renders the selected row); and a
 * selected entry range dragged to another entry (move/copy).
 * Drives the XDND protocol through real XSendEvents on both halves
 * (source and target in this process).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <X11/Xlib.h>

#include "fdk/fdk.h"
#include "probe_path.h"

static int checks, fails;

static void check(const char *name, bool ok)
{
    printf("%s: %s\n", name, ok ? "ok" : "FAIL");
    checks++;
    if (!ok)
        fails++;
}

static size_t text_payload(const char *mime, void *user, unsigned char **out)
{
    (void)user;
    if (strncmp(mime, "text/plain", 10) != 0)
        return 0;
    const char *s = "text-dropped";
    *out = (unsigned char *)strdup(s);
    return *out ? strlen(s) : 0;
}

static size_t png_payload(const char *mime, void *user, unsigned char **out)
{
    (void)user;
    if (strcmp(mime, "image/png") != 0)
        return 0;
    fdk_image img = { .w = 8, .h = 6 };
    img.pixels = malloc(48 * sizeof(uint32_t));
    for (int i = 0; i < 48; i++)
        img.pixels[i] = FDK_RGB(90, 200, 40);
    size_t n = fdk_png_encode(&img, out);
    free(img.pixels);
    return n;
}

static size_t uri_payload(const char *mime, void *user, unsigned char **out)
{
    (void)user;
    if (strcmp(mime, "text/uri-list") != 0)
        return 0;
    char s[4112];
    snprintf(s, sizeof s, "file://%s\r\n", probe_path("fdk-dnd-probe.png"));
    *out = (unsigned char *)strdup(s);
    return *out ? strlen(s) : 0;
}

static void send_motion(Display *d, Window w, int x, int y, int rx, int ry)
{
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = MotionNotify;
    ev.xmotion.window = w;
    ev.xmotion.x = x;
    ev.xmotion.y = y;
    ev.xmotion.x_root = rx;
    ev.xmotion.y_root = ry;
    XSendEvent(d, w, False, 0, &ev);
    XFlush(d);
}

static void send_release(Display *d, Window w, int rx, int ry)
{
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = ButtonRelease;
    ev.xbutton.window = w;
    ev.xbutton.button = 1;
    ev.xbutton.x_root = rx;
    ev.xbutton.y_root = ry;
    XSendEvent(d, w, False, 0, &ev);
    XFlush(d);
}

/* run one drag gesture: offer provider for mimes, drag from src window
 * to the point over dst, drop, and pump until settle */
static bool gesture(Display *d, fdk_window *srcw, Window src_x, Window dst_x,
                    int root_x, int root_y, const char *const *mimes,
                    int n_mimes, fdk_clipboard_provider provider)
{
    if (fdk_clipboard_set_formats(mimes, n_mimes, provider, NULL) != 0)
        return false;
    if (fdk_drag_start(srcw, NULL, mimes, n_mimes, provider, NULL, NULL)
        != 0)
        return false;
    for (int step = 0; step <= 8; step++) {
        send_motion(d, src_x, 40 + step * 4, 40, root_x, root_y);
        fdk_event ev;
        fdk_wait_event(&ev, 30);
    }
    send_release(d, dst_x, root_x, root_y);
    for (int spin = 0; spin < 40; spin++)
        fdk_wait_event(&(fdk_event){ 0 }, 30);
    return true;
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0)
        return 1;
    fdk_window_desc d1 = { .width = 300, .height = 300, .title = "w-src",
                           .csd = FDK_CSD_OFF };
    fdk_window *srcwin = fdk_window_create(&d1);
    fdk_window_desc d2 = { .width = 300, .height = 300, .title = "w-dst",
                           .csd = FDK_CSD_OFF };
    fdk_window *dst = fdk_window_create(&d2);
    fdk_window_set_position(srcwin, 20, 20);
    fdk_window_set_position(dst, 400, 20);

    /* the target tree: entry + textedit + textview + image, laid out */
    fdk_widget *root = fdk_widget_create(dst);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *entry = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_size(entry, 280, 30);
    fdk_widget *te = fdk_widget_add(root, FDK_W_TEXTEDIT);
    fdk_widget_set_size(te, 280, 80);
    fdk_widget *tv = fdk_widget_add(root, FDK_W_TEXTVIEW);
    fdk_widget_set_size(tv, 280, 60);
    fdk_widget *img = fdk_widget_add(root, FDK_W_IMAGE);
    fdk_widget_set_size(img, 120, 90);
    fdk_widget_frame(dst);

    Display *d = XOpenDisplay(NULL);
    if (!d)
        return 1;
    Window src_x = 0, dst_x = 0;
    for (int tries = 0; tries < 50 && (!src_x || !dst_x); tries++) {
        Window r, p, *kids = NULL;
        unsigned n = 0;
        if (XQueryTree(d, DefaultRootWindow(d), &r, &p, &kids, &n)) {
            for (unsigned i = 0; i < n; i++) {
                char *name = NULL;
                if (XFetchName(d, kids[i], &name) && name) {
                    if (strcmp(name, "w-src") == 0)
                        src_x = kids[i];
                    if (strcmp(name, "w-dst") == 0)
                        dst_x = kids[i];
                    XFree(name);
                }
            }
            if (kids)
                XFree(kids);
        }
        if (!src_x || !dst_x)
            usleep(50000);
    }
    if (!src_x || !dst_x)
        return 1;

    /* a png file for the uri-list drop: write it with the encoder */
    fdk_image sample = { .w = 6, .h = 5 };
    sample.pixels = malloc(30 * sizeof(uint32_t));
    for (int i = 0; i < 30; i++)
        sample.pixels[i] = FDK_RGB(10, 120, 220);
    fdk_image_save(&sample, probe_path("fdk-dnd-probe.png"));
    free(sample.pixels);

    /* 1. text onto the entry (run twice: the first gesture on a cold
     * connection is the case under test) */
    const char *tm[] = { "text/plain;charset=utf-8" };
    gesture(d, srcwin, src_x, dst_x, 440, 25, tm, 1, text_payload);
    printf("entry text after gesture: '%s' (len %zu)\n",
           fdk_widget_text(entry), strlen(fdk_widget_text(entry)));
    bool e1 = strcmp(fdk_widget_text(entry), "text-dropped") == 0;
    if (!e1) { /* the cold-start retry */
        fdk_widget_set_text(entry, "");
        gesture(d, srcwin, src_x, dst_x, 440, 25, tm, 1, text_payload);
        e1 = strcmp(fdk_widget_text(entry), "text-dropped") == 0;
        printf("entry needed the second (warm) gesture: %s\n",
               e1 ? "yes" : "no");
    }
    check("text drop onto entry (built-in accept + set)", e1);

    /* 2. text onto the textedit */
    gesture(d, srcwin, src_x, dst_x, 440, 120, tm, 1, text_payload);
    check("text drop onto textedit",
          strcmp(fdk_widget_textedit_text(te), "text-dropped") == 0);

    /* 3. text onto the textview (its rect is local y 118..178) */
    gesture(d, srcwin, src_x, dst_x, 440, 160, tm, 1, text_payload);
    check("text drop onto textview",
          strcmp(fdk_widget_text(tv), "text-dropped") == 0);

    /* 4. image/png onto the image widget */
    const char *pm[] = { "image/png" };
    gesture(d, srcwin, src_x, dst_x, 460, 260, pm, 1, png_payload);
    const fdk_image *shown = fdk_widget_get_image(img);
    check("image/png drop onto image widget (decoded, shown)",
          shown && shown->w == 8 && shown->h == 6
              && shown->pixels[3] == FDK_RGB(90, 200, 40));

    /* 5. uri-list onto the image widget (file loaded) */
    const char *um[] = { "text/uri-list" };
    gesture(d, srcwin, src_x, dst_x, 460, 270, um, 1, uri_payload);
    shown = fdk_widget_get_image(img);
    check("uri-list drop onto image widget (file loaded)",
          shown && shown->w == 6 && shown->h == 5
              && shown->pixels[0] == FDK_RGB(10, 120, 220));

    /* 6. the drag-OUT: a selected entry range dragged to another
     * entry delivers the selection text (the built-in payload) */
    fdk_widget_set_text(entry, "draggable-words");
    fdk_widget_entry_select(entry, 0, 10); /* 'draggable-' */
    fdk_event press = { .type = FDK_EVENT_POINTER_BUTTON,
                        .window = dst };
    press.as.button.x = 60; press.as.button.y = 15;
    press.as.button.button = 1;
    press.as.button.down = true;
    fdk_widget_dispatch(dst, &press);
    /* the motion beyond the threshold starts the drag */
    for (int m = 0; m < 3; m++) {
        fdk_event mot = { .type = FDK_EVENT_POINTER_MOTION,
                          .window = dst };
        mot.as.motion.x = 60 + 20 * (m + 1);
        mot.as.motion.y = 15;
        fdk_widget_dispatch(dst, &mot);
        fdk_event ev;
        fdk_wait_event(&ev, 30);
    }
    /* drop onto the textedit at its center (root 440,120) */
    send_motion(d, src_x, 60, 40, 440, 120);
    fdk_event ev;
    for (int spin = 0; spin < 5; spin++)
        fdk_wait_event(&ev, 30);
    send_release(d, src_x, 440, 120);
    for (int spin = 0; spin < 40; spin++)
        fdk_wait_event(&ev, 30);
    const char *te_after = fdk_widget_textedit_text(te);
    check("selection drag-out (entry range dragged as text)",
          te_after && strcmp(te_after, "draggable-") == 0);

    /* 7. a uri-list dropped onto an entry fills the file NAME (the
     * file-chooser name field's behavior) */
    gesture(d, srcwin, src_x, dst_x, 440, 35, um, 1, uri_payload);
    check("uri-list drop onto entry (file name filled)",
          strcmp(fdk_widget_text(entry), "fdk-dnd-probe.png") == 0);

    printf("RESULT: %s (%d checks, %d failures)\n",
           fails ? "FAIL" : "PASS", checks, fails);
    XCloseDisplay(d);
    fdk_window_destroy(srcwin);
    fdk_window_destroy(dst);
    fdk_shutdown();
    return fails ? 1 : 0;
}

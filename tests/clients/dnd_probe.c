/*
 * dnd_probe — XDND v5 end to end, both halves of the protocol in ONE
 * process with two windows: the source window starts a drag
 * (fdk_drag_start + the clipboard provider), real X motion events
 * drive Enter/Position, a real ButtonRelease fires the XdndDrop, the
 * TARGET side answers Status from the widget under the pointer,
 * requests the selection and delivers the bytes to the entry's
 * on_drop. With --own it is the source half of the two-process pair
 * (dnd_probe_peer.c is the target half).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <X11/Xlib.h>

#include "fdk/fdk.h"

static char got_payload[256];
static bool got;

static void on_drop(fdk_widget *w, const char *mime,
                    const unsigned char *data, size_t len, int x, int y)
{
    (void)w; (void)x; (void)y;
    if (mime && strcmp(mime, "text/plain;charset=utf-8") == 0 && len < 256) {
        memcpy(got_payload, data, len);
        got_payload[len] = '\0';
        got = true;
    }
}

static size_t provider(const char *mime, void *user, unsigned char **out)
{
    (void)user;
    if (strcmp(mime, "text/plain;charset=utf-8") != 0)
        return 0;
    *out = (unsigned char *)strdup("dropped-payload");
    return *out ? 15 : 0;
}

/* the real X events the gesture needs, sent to our own windows so the
 * backend's MotionNotify/Release paths run exactly as with a pointer */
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

int main(int argc, char **argv)
{
    bool own = argc > 1 && strcmp(argv[1], "--own") == 0;
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d1 = { .width = 300, .height = 200, .title = "dnd-src",
                           .csd = FDK_CSD_OFF };
    fdk_window *src = fdk_window_create(&d1);
    fdk_window_desc d2 = { .width = 300, .height = 200, .title = "dnd-dst",
                           .csd = FDK_CSD_OFF };
    fdk_window *dst = fdk_window_create(&d2);
    if (!src || !dst)
        return 1;

    fdk_widget *root = fdk_widget_create(dst);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *entry = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_size(entry, 290, 30);
    const char *mimes[] = { "text/plain;charset=utf-8" };
    fdk_widget_set_drop_mimes(entry, mimes, 1, on_drop, NULL);

    /* position the two windows apart (no WM in the Xvfb harness:
     * without this both stack at 0,0 and cover each other) */
    fdk_window_set_position(src, 20, 20);
    fdk_window_set_position(dst, 340, 20);

    if (own) {
        /* the cross-process half: this is the SOURCE. Drop our own
         * second window first — the peer-lookup finds 'dnd-dst' by
         * TITLE and ours would shadow the real peer's window. */
        fdk_window_destroy(dst);
        dst = NULL;
        /* The peer (dnd_peer) already has its window up; drive the
         * gesture to the peer's window and drop there. */
        fdk_window_set_position(src, 20, 20);
        Display *dd = XOpenDisplay(NULL);
        if (!dd)
            return 1;
        Window peer = 0;
        for (int tries = 0; tries < 60 && !peer; tries++) {
            Window r, p, *kids = NULL;
            unsigned n = 0;
            if (XQueryTree(dd, DefaultRootWindow(dd), &r, &p, &kids, &n)) {
                for (unsigned i = 0; i < n; i++) {
                    char *name = NULL;
                    if (XFetchName(dd, kids[i], &name) && name
                        && strcmp(name, "dnd-dst") == 0)
                        peer = kids[i];
                    if (name)
                        XFree(name);
                }
                if (kids)
                    XFree(kids);
            }
            if (!peer)
                usleep(100000);
        }
        if (!peer) {
            printf("no peer window found\n");
            return 1;
        }
        /* this process's source window's XID (by title, same walk as
         * the single-process path) */
        Window own_x = 0;
        for (int tries = 0; tries < 60 && !own_x; tries++) {
            Window r, p, *kids = NULL;
            unsigned n = 0;
            if (XQueryTree(dd, DefaultRootWindow(dd), &r, &p, &kids, &n)) {
                for (unsigned i = 0; i < n; i++) {
                    char *name = NULL;
                    if (XFetchName(dd, kids[i], &name) && name
                        && strcmp(name, "dnd-src") == 0)
                        own_x = kids[i];
                    if (name)
                        XFree(name);
                }
                if (kids)
                    XFree(kids);
            }
            if (!own_x)
                usleep(100000);
        }
        if (!own_x)
            return 1;
        const char *m[] = { "text/plain;charset=utf-8" };
        if (fdk_clipboard_set_formats(m, 1, provider, NULL) != 0
            || fdk_drag_start(src, NULL, m, 1, provider, NULL, NULL) != 0)
            return 1;
        printf("source dragging\n");
        fflush(stdout);
        for (int step = 0; step <= 12; step++) {
            int rx = 340 + step * 4, ry = 40;
            send_motion(dd, own_x, 20 + step * 4, 20, rx, ry);
            fdk_event ev;
            fdk_wait_event(&ev, 30);
        }
        send_release(dd, own_x, 340 + 48, 40);
        for (int spin = 0; spin < 50; spin++)
            fdk_wait_event(&(fdk_event){ 0 }, 40);
        printf("source done\n");
        XCloseDisplay(dd);
        fdk_window_destroy(src);
        fdk_window_destroy(dst);
        fdk_shutdown();
        return 0;
    }

    Display *d = XOpenDisplay(NULL);
    if (!d)
        return 1;
    /* the XIDs: through the FDK API (the backend keeps them internal)
     * — the probe finds its windows by title, like dialog_probe */
    Window src_x = 0, dst_x = 0;
    for (int tries = 0; tries < 50 && (!src_x || !dst_x); tries++) {
        Window root_ret, parent, *kids = NULL;
        unsigned nkids = 0;
        if (XQueryTree(d, DefaultRootWindow(d), &root_ret, &parent, &kids,
                       &nkids)) {
            for (unsigned i = 0; i < nkids; i++) {
                char *name = NULL;
                if (XFetchName(d, kids[i], &name) && name) {
                    if (strcmp(name, "dnd-src") == 0)
                        src_x = kids[i];
                    if (strcmp(name, "dnd-dst") == 0)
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
    if (!src_x || !dst_x) {
        printf("could not find the two windows\n");
        return 1;
    }

    /* register the provider on the CLIPBOARD (the drag's payload) */
    if (fdk_clipboard_set_formats(mimes, 1, provider, NULL) != 0) {
        printf("set_formats failed: %s\n", fdk_last_error());
        return 1;
    }
    /* B9: allow copy+move and PREFER move — the XDND positions must
     * carry move, the target's status must echo it, and the finished
     * report must come back as move (never a silent substitution) */
    if (fdk_drag_set_actions(FDK_DND_COPY | FDK_DND_MOVE,
                             FDK_DND_MOVE) != 0) {
        printf("set_actions failed: %s\n", fdk_last_error());
        return 1;
    }
    uint32_t swatch[16*16];
    for (unsigned j=0;j<256;j++) swatch[j]=0xff0099ff;
    fdk_image icon={.w=16,.h=16,.pixels=swatch};
    if (fdk_drag_set_preview(&icon)) return 1;
    if (fdk_drag_start(src, NULL, mimes, 1, provider, NULL, NULL) != 0) {
        printf("drag_start failed: %s\n", fdk_last_error());
        return 1;
    }
    printf("drag started\n");
    fflush(stdout);

    fdk_widget_frame(dst); /* lay the tree out: the entry needs its
                              * rectangle for the widget search */

    /* the gesture: motions over the target window (its 0..300 coords
     * map to the same root region), then the release drops */
    int over_x = 40, over_y = 40;
    for (int step = 0; step <= 10 && !got; step++) {
        int rx = 340 + step * 5, ry = over_y;
        send_motion(d, dst_x, over_x + step * 5, over_y, rx, ry);
        for (int spin = 0; spin < 20 && !got; spin++) {
            fdk_event ev;
            if (!fdk_wait_event(&ev, 20))
                break;
            if (ev.type == FDK_EVENT_DRAG_END)
                break;
        }
    }
    Window root_check, parent_check, *children=NULL;
    unsigned nchildren=0;
    int preview=0;
    if (XQueryTree(d,DefaultRootWindow(d),&root_check,&parent_check,&children,&nchildren)) {
        for (unsigned i=0;i<nchildren;i++) {
            XWindowAttributes attr;
            if (XGetWindowAttributes(d,children[i],&attr) && attr.override_redirect &&
                attr.map_state==IsViewable && attr.width==16 && attr.height==16)
                preview++;
        }
        if (children) XFree(children);
    }
    if (!preview) { puts("missing drag preview"); return 1; }
    if (!got)
        send_release(d, dst_x, 340 + 50, over_y);
    for (int spin = 0; spin < 40 && !got; spin++) {
        fdk_event ev;
        if (!fdk_wait_event(&ev, 20))
            break;
    }
    /* keep the windows up briefly so an external inspector can see
     * them (debugging aid; the selftest does not rely on it) */
    for (int i = 0; i < 60; i++) {
        fdk_event ev;
        if (!fdk_wait_event(&ev, 50))
            continue;
    }
    unsigned act = fdk_drag_last_action();
    printf("%s: %s\n", got ? "delivered" : "NOT delivered", got_payload);
    printf("action: %s\n", act == FDK_DND_MOVE ? "move"
                           : act == FDK_DND_COPY ? "copy"
                           : act == FDK_DND_LINK ? "link" : "none");
    printf("RESULT: %s\n",
           got && act == FDK_DND_MOVE ? "PASS" : "FAIL");
    XCloseDisplay(d);
    fdk_window_destroy(src);
    fdk_window_destroy(dst);
    fdk_shutdown();
    return got ? 0 : 1;
}

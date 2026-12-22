/* event_phases — Phase 1's event propagation, size negotiation and
 * gesture arbitration as a deterministic probe: it builds a small
 * tree, lays it out, then feeds SYNTHETIC events straight through
 * fdk_widget_dispatch (no watchdogs, no timing). It checks the
 * capture/target/bubble order, the consumption rule (arbitration),
 * focus-chain key propagation, the pinch recognizer's claims, the
 * app-accelerator binding, both-directions size requests and the
 * baseline. Exits non-zero on any failure.
 */
#include "fdk/fdk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(bool ok, const char *what)
{
    printf("  %-56s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok)
        failures++;
}

static char log_buf[128];

static void log_evt(const char *tag)
{
    if (strlen(log_buf) + strlen(tag) + 1 < sizeof(log_buf))
        strcat(log_buf, tag);
}

/* --------------------------------------------------------- the hooks */

static bool capture_root(fdk_widget *w, const fdk_event *ev,
                         void *user)
{
    (void)w; (void)ev; (void)user;
    log_evt("C(root)");
    return false;  /* observing, not consuming */
}

static bool bubble_middle(fdk_widget *w, const fdk_event *ev,
                          void *user)
{
    (void)w; (void)ev; (void)user;
    log_evt("B(mid)");
    return false;
}

static bool consume_all(fdk_widget *w, const fdk_event *ev,
                        void *user)
{
    (void)w; (void)ev; (void)user;
    log_evt("C2(greedy)");
    return true;  /* the arbitration winner: nothing else runs */
}

static bool key_capture_root(fdk_widget *w, const fdk_event *ev,
                             void *user)
{
    (void)user;
    if (ev->type == FDK_EVENT_KEY && ev->as.key.down) {
        log_evt("K(root)");
        (void)w;
    }
    return false;
}

static void on_click_btn(fdk_widget *w, void *user)
{
    (void)w; (void)user;
    log_evt("T(btn)");
}

/* the pinch callbacks */
static int outer_pinches, inner_pinches;

static void outer_pinch(fdk_widget *w, double scale, void *user)
{
    (void)w; (void)user;
    outer_pinches++;
    printf("    outer pinch claimed (scale %.2f)\n", scale);
}

static void inner_pinch(fdk_widget *w, double scale, void *user)
{
    (void)w; (void)user; (void)scale;
    inner_pinches++;
}

/* -------------------------------------------------- the custom widget */

static void custom_measure(fdk_widget *w, int *width, int *height,
                           void *user)
{
    (void)w; (void)user;
    *width = 200;
    *height = 40;
}

static void custom_size_request(fdk_widget *w, int *min_w, int *min_h,
                                int *nat_w, int *nat_h, void *user)
{
    (void)w; (void)user;
    *min_w = 60;
    *min_h = 20;
    *nat_w = 200;
    *nat_h = 40;
}

static int custom_baseline(fdk_widget *w, void *user)
{
    (void)w; (void)user;
    return 12;
}

/* the app action */
static int action_runs;
static void on_save(fdk_action_group *g, const char *name,
                    void *user)
{
    (void)g; (void)name; (void)user;
    action_runs++;
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc wd = { .width = 400, .height = 300,
                           .title = "phases" };
    fdk_window *win = fdk_window_create(&wd);
    if (!win)
        return 1;
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 8, 8);
    fdk_widget *middle = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(middle, FDK_DIR_V, FDK_ALIGN_FILL, 4, 4);
    fdk_widget *btn = fdk_widget_add(middle, FDK_W_BUTTON);
    fdk_widget_set_text(btn, "Hit");
    fdk_widget_handlers h = { .on_click = on_click_btn };
    fdk_widget_set_handlers(btn, &h, NULL);

    fdk_widget *label = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(label, "A label with a baseline");

    fdk_widget *custom = fdk_widget_add(root, FDK_W_CUSTOM);
    fdk_widget_set_custom(
        custom,
        &(fdk_custom_hooks){ .measure = custom_measure,
                             .size_request = custom_size_request,
                             .baseline = custom_baseline },
        NULL);

    /* lay the tree out so hit-testing has real rectangles */
    fdk_widget_frame(win);

    fdk_widget_add_capture(root, capture_root, NULL);
    fdk_widget_add_bubble(middle, bubble_middle, NULL);

    printf("phases: capture -> target -> bubble, and consumption\n");
    fdk_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.window = win;
    int bx, by, bw, bh;
    fdk_widget_rect(btn, &bx, &by, &bw, &bh);
    /* an unhandled wheel over the button: the capture runs, the
     * target declines, the bubble climbs back. WHEEL/SCROLL address
     * the LAST pointer position, so park the pointer there first
     * (the motion's own capture run is logged and reset away) */
    ev.type = FDK_EVENT_POINTER_MOTION;
    ev.as.motion.x = bx + bw / 2;
    ev.as.motion.y = by + bh / 2;
    log_buf[0] = '\0';
    fdk_widget_dispatch(win, &ev);
    log_buf[0] = '\0';
    ev.type = FDK_EVENT_POINTER_WHEEL;
    ev.as.wheel.dx = 0;
    ev.as.wheel.dy = 1;
    fdk_widget_dispatch(win, &ev);
    check(strcmp(log_buf, "C(root)B(mid)") == 0,
          "capture first, no target handling, then the bubble");
    if (strcmp(log_buf, "C(root)B(mid)") != 0)
        printf("    actual: \"%s\"\n", log_buf);
    /* the click path: the capture sees each event (down and up),
     * the target consumes it, the bubble never runs for it */
    ev.type = FDK_EVENT_POINTER_BUTTON;
    ev.as.button.x = bx + bw / 2;
    ev.as.button.y = by + bh / 2;
    ev.as.button.button = 1;
    log_buf[0] = '\0';
    ev.as.button.down = true;
    fdk_widget_dispatch(win, &ev);
    ev.as.button.down = false;
    fdk_widget_dispatch(win, &ev);
    check(strcmp(log_buf, "C(root)C(root)T(btn)") == 0,
          "capture per event; the target's click consumes (no "
          "bubble)");
    if (strcmp(log_buf, "C(root)C(root)T(btn)") != 0)
        printf("    actual: \"%s\"\n", log_buf);
    /* plain buttons do not take keyboard focus in this toolkit; the
     * click handler running (T(btn)) is the target-phase proof */

    printf("arbitration: a consuming capture wins outright\n");
    uint64_t greedy = fdk_widget_add_capture(root, consume_all, NULL);
    log_buf[0] = '\0';
    ev.as.button.down = true;
    fdk_widget_dispatch(win, &ev);
    ev.as.button.down = false;
    fdk_widget_dispatch(win, &ev);
    check(strcmp(log_buf, "C2(greedy)C2(greedy)") == 0,
          "a consumed capture skips target and bubble");
    fdk_widget_remove_hook(root, greedy);
    log_buf[0] = '\0';
    ev.as.button.down = true;
    fdk_widget_dispatch(win, &ev);
    ev.as.button.down = false;
    fdk_widget_dispatch(win, &ev);
    check(strcmp(log_buf, "C(root)C(root)T(btn)") == 0,
          "removing the hook restores the flow");
    if (strcmp(log_buf, "C(root)C(root)T(btn)") != 0)
        printf("    actual: \"%s\"\n", log_buf);

    printf("keys travel the focus chain\n");
    fdk_widget_add_capture(root, key_capture_root, NULL);
    fdk_widget_focus(btn);
    log_buf[0] = '\0';
    ev.type = FDK_EVENT_KEY;
    ev.as.key.down = true;
    ev.as.key.sym = FDK_KEY_NONE;
    ev.as.key.codepoint = 'x';
    ev.as.key.mods = 0;
    fdk_widget_dispatch(win, &ev);
    check(strstr(log_buf, "K(root)") != NULL,
          "a key event reaches the root's capture");

    printf("gesture arbitration: the outer capture claims the pinch\n");
    fdk_gesture *outer = fdk_gesture_pinch_new(root, 1.2, outer_pinch,
                                               NULL);
    fdk_gesture *inner = fdk_gesture_pinch_new(middle, 1.5,
                                               inner_pinch, NULL);
    check(outer && inner, "two pinch recognizers attached");
    ev.type = FDK_EVENT_GESTURE;
    ev.as.gesture.dx = 0;
    ev.as.gesture.dy = 0;
    ev.as.gesture.rotation = 0;
    outer_pinches = inner_pinches = 0;
    /* increments of 0.2: the outer (root — capture runs FIRST)
     * crosses its 1.2 on every event and CLAIMS; the inner, further
     * down the capture order, never sees an event and never
     * accumulates. That is gesture arbitration: the outer wins. */
    for (int i = 0; i < 4; i++) {
        ev.as.gesture.scale = 0.2f;
        fdk_widget_dispatch(win, &ev);
    }
    check(outer_pinches == 4 && inner_pinches == 0,
          "the outer recognizer claimed every event, the inner "
          "never ran");

    printf("size requests and baselines\n");
    int min_w, min_h, nat_w, nat_h;
    check(fdk_widget_size_request(custom, &min_w, &min_h, &nat_w,
                                  &nat_h) &&
              min_w == 60 && min_h == 20 && nat_w == 200 &&
              nat_h == 40,
          "the custom widget separates min from natural");
    check(fdk_widget_size_request(btn, &min_w, &min_h, &nat_w,
                                  &nat_h) &&
              min_w == nat_w && min_h == nat_h,
          "built-ins report min = natural");
    check(fdk_widget_baseline(label) > 0, "a label has a baseline");
    check(fdk_widget_baseline(middle) == -1, "a container does not");
    check(fdk_widget_baseline(custom) == 12, "the custom baseline "
          "hook");

    printf("the built-in layouts live on the manager interface\n");
    {
        /* two identical trees: one default, one with the built-in
         * manager installed — the rects must match exactly */
        fdk_widget *plain = fdk_widget_add(root, FDK_W_CONTAINER);
        fdk_widget_set_layout(plain, FDK_DIR_H, FDK_ALIGN_FILL, 6, 4);
        fdk_widget *manager = fdk_widget_add(root, FDK_W_CONTAINER);
        fdk_widget_set_layout(manager, FDK_DIR_H, FDK_ALIGN_FILL, 6,
                              4);
        fdk_layout_manager *lm = fdk_layout_builtin_new();
        check(lm && fdk_widget_set_layout_manager(manager, lm) == 0,
              "the built-in manager installs");
        /* the container owns the reference once installed — the
         * creation pointer is simply dropped (per the docs) */
        for (int i = 0; i < 3; i++) {
            char label[2] = { (char)('a' + i), 0 };
            fdk_widget *a = fdk_widget_add(plain, FDK_W_BUTTON);
            fdk_widget_set_text(a, label);
            fdk_widget *b = fdk_widget_add(manager, FDK_W_BUTTON);
            fdk_widget_set_text(b, label);
        }
        fdk_widget_frame(win);
        int ox, oy, ow, oh, tx, ty, tw, th;
        fdk_widget_rect(plain, &ox, &oy, &ow, &oh);
        fdk_widget_rect(manager, &tx, &ty, &tw, &th);
        check(ow == tw && oh == th, "the two containers measure "
              "alike");
        bool same = true;
        for (int i = 0; i < 3; i++) {
            int px, py, pw, ph, mx, my, mw2, mh2;
            fdk_widget_rect(fdk_widget_child_at(plain, i), &px, &py,
                            &pw, &ph);
            fdk_widget_rect(fdk_widget_child_at(manager, i), &mx,
                            &my, &mw2, &mh2);
            /* RELATIVE to each container's origin: the trees sit at
             * different places in the window */
            if (px - ox != mx - tx || py - oy != my - ty ||
                pw != mw2 || ph != mh2)
                same = false;
        }
        check(same, "the manager path lays out identically to the "
              "default");
    }

    printf("the app's accelerators bind into the window's keys\n");
    fdk_app *app = fdk_app_new(NULL);  /* no single instance */
    fdk_action_group *acts = fdk_app_actions(app);
    fdk_action_group_add(acts, "save", on_save, NULL);
    fdk_app_add_accelerator(app, "save", "Ctrl+S");
    check(fdk_window_set_app(win, app) == 0, "the window binds the "
          "app");
    action_runs = 0;
    fdk_widget_focus(btn);  /* a focus target, like a real app */
    ev.type = FDK_EVENT_KEY;
    ev.as.key.down = true;
    ev.as.key.sym = FDK_KEY_NONE;
    ev.as.key.codepoint = 's';
    ev.as.key.mods = FDK_MOD_CTRL;
    bool handled = fdk_widget_dispatch(win, &ev);
    check(handled && action_runs == 1, "Ctrl+S activated the app's "
          "action through the window");
    fdk_object_unref((fdk_object *)app);

    fdk_window_destroy(win);
    fdk_shutdown();
    printf("done (%d failures)\n", failures);
    return failures ? 1 : 0;
}

/*
 * csd_demo — FDK draws the window chrome itself (client-side
 * decorations).
 *
 * The window's title bar, the minimize/maximize/close buttons,
 * drag-to-move and the edge/corner resize zones are FDK's own — no
 * window-manager chrome is requested (X11: the Motif no-decoration
 * hints Openbox and friends honor; Wayland: zxdg_decoration_manager_v1
 * CLIENT mode). The demo exercises all of it: drag the bar to move,
 * drag the edges or corners to resize (the cursor tells you which),
 * double-click the bar to maximize, and use the three buttons. The
 * widget row below toggles the chrome at run time, retitles the
 * window, and the readout shows the canvas (window) size against the
 * content rectangle FDK reports — the widgets always fill exactly the
 * content area.
 *
 * Runs on X11 and Wayland; FDK_CSD=0 shows the same app without chrome.
 */
#include "args.h"

static fdk_window *g_win;
static fdk_widget *g_info;
static fdk_widget *g_btn_csd;
static bool g_csd_on;

static void set_info(void)
{
    if (!g_win || !g_info)
        return;
    int w, h, cx, cy, cw, ch;
    fdk_window_get_size(g_win, &w, &h);
    fdk_window_content_rect(g_win, &cx, &cy, &cw, &ch);
    char buf[256];
    snprintf(buf, sizeof(buf),
             "canvas %dx%d — content %dx%d at (%d,%d) — csd %s, "
             "maximized %s",
             w, h, cw, ch, cx, cy,
             fdk_window_csd(g_win) ? "on" : "off",
             fdk_window_maximized(g_win) ? "yes" : "no");
    fdk_widget_set_text(g_info, buf);
}

static void on_click(fdk_widget *w, void *user)
{
    (void)w;
    const char *which = user;
    if (strcmp(which, "title") == 0)
        fdk_window_set_title(g_win, "CSD Demo — retitled from a button");
    else if (strcmp(which, "min") == 0)
        fdk_window_minimize(g_win);
    else if (strcmp(which, "max") == 0)
        fdk_window_set_maximized(g_win, !fdk_window_maximized(g_win));
    else if (strcmp(which, "csd") == 0) {
        g_csd_on = !g_csd_on;
        fdk_window_set_csd(g_win, g_csd_on);
        fdk_widget_set_text(g_btn_csd, g_csd_on ? "Remove FDK title bar"
                                                : "Add FDK title bar");
    }
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;

    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }

    fdk_window_desc desc = {
        .width = 640,
        .height = 480,
        .title = "CSD Demo",
        .app_id = "org.fadeddream.fdk.csd",
        .resizable = true,
        .csd = FDK_CSD_ON,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    g_win = win;
    g_csd_on = fdk_window_csd(win);

    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_START, 12, 10);

    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_START, 0, 8);

    fdk_widget_handlers h;
    memset(&h, 0, sizeof(h));
    h.on_click = on_click;

    fdk_widget *b;
    b = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(b, "Retitle");
    fdk_widget_set_handlers(b, &h, (void *)"title");

    b = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(b, "Minimize");
    fdk_widget_set_handlers(b, &h, (void *)"min");

    b = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(b, "Maximize");
    fdk_widget_set_handlers(b, &h, (void *)"max");

    g_btn_csd = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(g_btn_csd, "Remove FDK title bar");
    fdk_widget_set_handlers(g_btn_csd, &h, (void *)"csd");

    g_info = fdk_widget_add(root, FDK_W_LABEL);
    set_info();

    fdk_event ev;
    bool esc = false;
    int presented = 0;
    while (!esc && !fdk_window_should_close(win)) {
        set_info(); /* the maximized flag can change asynchronously */
        fdk_widget_frame(win);
        presented++;
        if (args.frames > 0 && !args.wait_close
            && presented >= args.frames)
            break;
        if (!fdk_wait_event(&ev, 16)) {
            /* false = the 16 ms timeout (repaint on the next pass) or
             * a backend failure (leave the loop) */
            if (fdk_last_error()[0])
                break;
            continue;
        }
        do {
            if (ev.type == FDK_EVENT_WINDOW_RESIZE)
                set_info();
            fdk_widget_dispatch(win, &ev);
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
                ev.as.key.sym == FDK_KEY_ESCAPE)
                esc = true;
        } while (fdk_next_event(&ev));
    }

    if (args.dump && !esc)
        fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

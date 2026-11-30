/*
 * widget_gallery — the Phase 3 example: the core widgets in a retained
 * tree with automatic layout, damage-driven redraw and callbacks.
 *
 * The whole UI is built from widget calls; the paint code lives in the
 * library. Interactions print to stdout ("click: ...", "edit: ...",
 * "toggle: ..."), so the self-test can verify behavior end to end.
 */
#include "args.h"

static void on_click(fdk_widget *w, void *user)
{
    printf("click: %s\n", fdk_widget_text(w));
    fflush(stdout); /* live output even through a pipe */
    (void)user;
}

static void on_edit(fdk_widget *w, void *user)
{
    printf("edit: '%s'\n", fdk_widget_text(w));
    fflush(stdout);
    (void)user;
}

static void on_change(fdk_widget *w, void *user)
{
    printf("toggle: %s = %d\n", fdk_widget_text(w),
           fdk_widget_checked(w));
    fflush(stdout);
    (void)user;
}

static void dump_rect(const char *name, fdk_widget *w)
{
    int x, y, wd, ht;
    fdk_widget_rect(w, &x, &y, &wd, &ht);
    printf("rect %s %d,%d %dx%d\n", name, x, y, wd, ht);
}

static fdk_widget *g_title, *g_b1, *g_b2, *g_entry, *g_cb, *g_radios[3];

static fdk_widget *build(fdk_window *win)
{
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_START, 12, 10);

    fdk_widget *title = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(title, "FDK widgets");
    g_title = title;

    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_CENTER, 0, 10);

    fdk_widget *b1 = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(b1, "Hello");
    fdk_widget_handlers hb1 = { .on_click = on_click };
    fdk_widget_set_handlers(b1, &hb1, NULL);
    g_b1 = b1;

    fdk_widget *b2 = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(b2, "World");
    fdk_widget_handlers hb2 = { .on_click = on_click };
    fdk_widget_set_handlers(b2, &hb2, NULL);
    g_b2 = b2;

    fdk_widget *entry = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_text(entry, "type here");
    fdk_widget_handlers he = { .on_edit = on_edit };
    fdk_widget_set_handlers(entry, &he, NULL);
    g_entry = entry;

    fdk_widget *cb = fdk_widget_add(root, FDK_W_CHECKBOX);
    fdk_widget_set_text(cb, "bold");
    g_cb = cb;
    fdk_widget_handlers hc = { .on_change = on_change };
    fdk_widget_set_handlers(cb, &hc, NULL);

    fdk_widget *radios = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(radios, FDK_DIR_V, FDK_ALIGN_START, 0, 4);
    const char *names[] = { "small", "medium", "large" };
    for (int i = 0; i < 3; i++) {
        fdk_widget *r = fdk_widget_add(radios, FDK_W_RADIO);
        fdk_widget_set_text(r, names[i]);
        g_radios[i] = r;
        fdk_widget_handlers hr = { .on_change = on_change };
        fdk_widget_set_handlers(r, &hr, NULL);
    }
    return root;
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
        .width = 360,
        .height = 420,
        .title = "FDK widget gallery",
        .app_id = "org.fadeddream.fdk.widgets",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }

    build(win); /* the tree must exist before it can be themed */

    if (getenv("FDK_THEME")) {
        fdk_theme theme;
        fdk_theme_default(&theme);
        if (fdk_theme_load(&theme, getenv("FDK_THEME")) == 0)
            fdk_widget_set_theme(win, &theme);
    }
    if (getenv("FDK_WIDGET_SCALE"))
        fdk_widget_set_scale(win, atof(getenv("FDK_WIDGET_SCALE")));

    int presented = 0;
    if (getenv("FDK_WIDGET_DEBUG")) {
        fdk_widget_frame(win); /* one frame lays the tree out */
        dump_rect("root", fdk_widget_parent(g_title));
        dump_rect("title", g_title);
        dump_rect("b1", g_b1);
        dump_rect("b2", g_b2);
        dump_rect("entry", g_entry);
        dump_rect("cb", g_cb);
        for (int i = 0; i < 3; i++) {
            char name[16];
            snprintf(name, sizeof(name), "radio%d", i);
            dump_rect(name, g_radios[i]);
        }
    }
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        presented++;

        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;

        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        fdk_widget_dispatch(win, &ev);
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down
            && ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }

    if (args.dump && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

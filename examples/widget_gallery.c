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
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_START, 12, 5);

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
    /* ---- C: the new widget set (slider, progress, spin, combo, switch,
   separator, groupbox, statusbar, toolbar, expander, link, split,
   tree, table, calendar) ---- */
    fdk_widget *sec = fdk_widget_add(root, FDK_W_SEPARATOR);
    (void)sec;
    fdk_widget *sl = fdk_widget_add(root, FDK_W_SLIDER);
    fdk_widget_slider_set_range(sl, 0, 100);
    fdk_widget_set_value(sl, 40);
    fdk_widget_set_tooltip(sl, "volume slider");
    fdk_widget *pg = fdk_widget_add(root, FDK_W_PROGRESS);
    fdk_widget_set_progress(pg, 0.6);
    fdk_widget *spn = fdk_widget_add(root, FDK_W_SPIN);
    fdk_widget_spin_set_range(spn, 0, 10);
    fdk_widget_set_value(spn, 5);
    fdk_widget *cbox = fdk_widget_add(root, FDK_W_COMBO);
    fdk_widget_set_text(cbox, "combo...");
    fdk_widget *sw = fdk_widget_add(root, FDK_W_SWITCH);
    fdk_widget_set_checked(sw, true);
    fdk_widget *grp = fdk_widget_add(root, FDK_W_GROUPBOX);
    fdk_widget_set_text(grp, "Group");
    fdk_widget *gl = fdk_widget_add(grp, FDK_W_LABEL);
    fdk_widget_set_text(gl, "inside the group");
    fdk_widget_set_size(grp, 140, 60);
    fdk_widget *bar = fdk_widget_add(root, FDK_W_STATUSBAR);
    fdk_widget_set_text(bar, "Ready — the C widget set");
    fdk_widget *tool = fdk_widget_add(root, FDK_W_TOOLBAR);
    fdk_widget_toolbar_item_add(tool, "New");
    fdk_widget_toolbar_item_add(tool, "Open");
    fdk_widget *ex = fdk_widget_add(root, FDK_W_EXPANDER);
    fdk_widget_set_text(ex, "More");
    fdk_widget *exl = fdk_widget_add(ex, FDK_W_LABEL);
    fdk_widget_set_text(exl, "expanded content");
    fdk_widget *lk = fdk_widget_add(root, FDK_W_LINK);
    fdk_widget_set_text(lk, "example.org");
    fdk_widget *split = fdk_widget_add(root, FDK_W_SPLIT);
    fdk_widget_set_size(split, 300, 80);
    fdk_widget_set_split_position(split, 0.5);
    fdk_widget *pl = fdk_widget_add(split, FDK_W_LABEL);
    fdk_widget_set_text(pl, "pane A");
    fdk_widget *pr = fdk_widget_add(split, FDK_W_LABEL);
    fdk_widget_set_text(pr, "pane B");
    fdk_widget *tree = fdk_widget_add(root, FDK_W_TREE);
    fdk_widget_set_size(tree, 180, 100);
    int docs = fdk_widget_tree_row_add(tree, -1, "Documents");
    fdk_widget_tree_row_add(tree, docs, "resume.pdf");
    fdk_widget_tree_row_add(tree, -1, "Pictures");
    fdk_widget *table = fdk_widget_add(root, FDK_W_TABLE);
    fdk_widget_set_size(table, 240, 90);
    fdk_widget_table_add_column(table, "Name");
    fdk_widget_table_add_column(table, "Size");
    fdk_widget_table_add_row(table, "banana", "42", NULL);
    fdk_widget_table_add_row(table, "apple", "7", NULL);
    fdk_widget *cal = fdk_widget_add(root, FDK_W_CALENDAR);
    fdk_widget_set_size(cal, 210, 170);
    fdk_widget_calendar_set(cal, 2026, 1);
    fdk_widget_set_tooltip(lk, "the link tooltip");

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
            /* "radio" + a full 11-digit int + NUL is 17 bytes: 16 was
             * one short for the worst case, which -Wformat-truncation
             * (on at -O1) rejects */
            char name[24];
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
